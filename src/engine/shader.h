#pragma once

struct alignas(16) CBData {
    int base[3][4];
    float wx[3][4];
    float wy[3][4];
    int size[4];
    int tile[4];
};

struct alignas(16) CTData {
    float gate[4];
    float rough[4];
    int mode[4];
    int size[4];
};

static const char kShader[] = R"HLSL(
Texture2D<float4> tex : register(t0);
cbuffer CB : register(b0) {
    int4 baseR, baseG, baseB;
    float4 wxR, wxG, wxB;
    float4 wyR, wyG, wyB;
    int4 sz;
    int4 tileInfo;
};
Texture2D<float> motionMask : register(t1);

static const float3 LW = float3(0.2126, 0.7152, 0.0722);

float3 SrgbToLin(float3 e) { return e <= 0.04045 ? e / 12.92 : pow((e + 0.055) / 1.055, 2.4); }
float3 LinToSrgb(float3 l) { l = max(l, 0); return l <= 0.0031308 ? l * 12.92 : 1.055 * pow(l, 1.0 / 2.4) - 0.055; }
float  Ramp(float e0, float e1, float x) { return smoothstep(e0, e1, x); }

Texture2D<float4> rawCur  : register(t5);
Texture2D<float4> rawOutB : register(t6);
Texture2D<float4> rawOutP : register(t7);
Texture2D<float4> rawShadow : register(t8);
cbuffer RAWCB : register(b2) { int4 rawFlags; };
bool RawKnown(int3 q, float4 v) {
    return (rawFlags.x != 0 && all(v.rgb == rawOutB.Load(q).rgb)) || (rawFlags.y != 0 && all(v.rgb == rawOutP.Load(q).rgb));
}

float4 InplaceOut(float3 rgb) {
    if (sz.w != 0) rgb = LinToSrgb(saturate(rgb));
    return float4(rgb, 1.0);
}

float4 VSMain(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}

float4 PSMain(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    if (sz.z == 2 && RawKnown(int3(p, 0), rawCur.Load(int3(p, 0)))) discard;
    if (tileInfo.z == 1 && p.x < sz.x / 3) return float4(1, 0, 1, 1);
    if (tileInfo.z == 2) {
        int3 q = int3(p, 0);
        if (p.x < sz.x / 3) return float4(1.0 - tex.Load(q).rgb, 1.0);
        if (p.x > (2 * sz.x) / 3) {
            float rr = tex.Load(int3(clamp(p + int2(6, 0), int2(0, 0), sz.xy), 0)).r;
            float bb = tex.Load(int3(clamp(p - int2(6, 0), int2(0, 0), sz.xy), 0)).b;
            return float4(rr, tex.Load(q).g, bb, 1.0);
        }
    }
    if (sz.z == 0 && motionMask.Load(int3(p / tileInfo.x, 0)) > 0.5) return float4(0, 0, 0, 0);
    float r = 0, g = 0, b = 0;
    float3 lo = float3(1e9, 1e9, 1e9), hi = float3(-1e9, -1e9, -1e9);
    [unroll] for (int j = 0; j < 4; j++) {
        [unroll] for (int i = 0; i < 4; i++) {
            int2 o = int2(i, j);
            float sr = tex.Load(int3(clamp(p + baseR.xy + o, int2(0, 0), sz.xy), 0)).r;
            float sg = tex.Load(int3(clamp(p + baseG.xy + o, int2(0, 0), sz.xy), 0)).g;
            float sb = tex.Load(int3(clamp(p + baseB.xy + o, int2(0, 0), sz.xy), 0)).b;
            r += wxR[i] * wyR[j] * sr;
            g += wxG[i] * wyG[j] * sg;
            b += wxB[i] * wyB[j] * sb;
            float3 sv = float3(sr, sg, sb);
            lo = min(lo, sv);
            hi = max(hi, sv);
        }
    }
    if (tileInfo.w != 0) {
        float3 a = lo, bb = hi;
        if (tileInfo.w > 0) { a = sqrt(max(a, 0.0)); bb = sqrt(max(bb, 0.0)); }
        float3 rg = bb - a;
        if (max(rg.x, max(rg.y, rg.z)) < abs(tileInfo.w) / 255.0) {
            if (sz.z != 0) return InplaceOut(tex.Load(int3(p, 0)).rgb);
            return float4(0, 0, 0, 0);
        }
    }
    if (tileInfo.y != 0) return float4(r, g, b, 1.0);
    if (sz.z != 0) return InplaceOut(saturate(float3(r, g, b)));
    return float4(saturate(float3(r, g, b)), 1.0);
}

float4 PSRawAdopt(float4 pos : SV_Position) : SV_Target {
    int3 q = int3(int2(pos.xy), 0);
    float4 v = rawCur.Load(q);
    if (RawKnown(q, v)) discard;
    return v;
}
void PSRawDiff(float4 pos : SV_Position) {
    int3 q = int3(pos.xy, 0);
    if (all(rawCur.Load(q).rgb == rawShadow.Load(q).rgb)) discard;
}
float4 PSReuseOut(float4 pos : SV_Position) : SV_Target {
    int3 q = int3(pos.xy, 0);
    float4 o = rawOutP.Load(q);
    if (all(rawCur.Load(q).rgb == o.rgb)) discard;
    return o;
}

void PSRawCount(float4 pos : SV_Position) {
    int3 q = int3(int2(pos.xy), 0);
    float4 v = rawCur.Load(q);
    if (RawKnown(q, v) || all(v.rgb == rawShadow.Load(q).rgb)) discard;
}

cbuffer SPARSECB : register(b3) {
    int4 spInfo;
    int4 spRect[32];
};
cbuffer SPMODECB : register(b4) {
    int4 spMode;
};
RWTexture2D<uint> spMaskOut : register(u0);
RWByteAddressBuffer spCount : register(u1);
Texture2D<uint> spMask : register(t9);

void PSClassify(float4 pos : SV_Position) {
    int2 p = int2(pos.xy);
    int3 q = int3(p, 0);
    float3 v = rawCur.Load(q).rgb, sh = rawShadow.Load(q).rgb, ob = rawOutB.Load(q).rgb, op = rawOutP.Load(q).rgb;
    bool inD = false;
    [loop] for (int i = 0; i < spInfo.w; i++) {
        int4 r = spRect[i];
        inD = inD || (p.x >= r.x && p.y >= r.y && p.x < r.z && p.y < r.w);
    }
    const bool changed = any(v != sh);
    const bool known = (rawFlags.x != 0 && all(v == ob)) || (rawFlags.y != 0 && all(v == op));
    uint bits = 0;
    if (inD) bits = changed ? 1 : 0;
    else if (!known) bits = changed ? 7 : 2;
    if (bits == 0) discard;
    int2 t = p / spInfo.x;
    if ((spMaskOut[t] & bits) != bits) {
        uint was;
        InterlockedOr(spMaskOut[t], bits, was);
        if ((bits & 4) != 0 && (was & 4) == 0) spCount.InterlockedAdd(0, 1, was);
    }
    if ((bits & 1) == 0) discard;
}

float4 VSTile(uint vid : SV_VertexID, uint iid : SV_InstanceID) : SV_Position {
    int2 t = int2(iid % (uint)spInfo.y, iid / (uint)spInfo.y);
    uint m = 0;
    if (spMode.y != 0) {
        [unroll] for (int dy = -1; dy <= 1; dy++)
            [unroll] for (int dx = -1; dx <= 1; dx++) {
                int2 n = t + int2(dx, dy);
                if (n.x >= 0 && n.y >= 0 && n.x < spInfo.y && n.y < spInfo.z) m |= spMask.Load(int3(n, 0));
            }
    } else {
        m = spMask.Load(int3(t, 0));
    }
    if ((m & (uint)spMode.x) == 0) return float4(0, 0, 0, 1);
    uint c = (vid == 1 || vid == 4 || vid == 5) ? 1u : 0u;
    uint d = (vid == 2 || vid == 3 || vid == 5) ? 1u : 0u;
    float2 px = min(float2((t + int2(c, d)) * spInfo.x), float2(spMode.zw));
    return float4(px.x / spMode.z * 2.0 - 1.0, 1.0 - px.y / spMode.w * 2.0, 0, 1);
}

struct Out2 { float4 a : SV_Target0; float4 b : SV_Target1; };
Out2 PSCopyPrev2(float4 pos : SV_Position) {
    float4 o = rawOutP.Load(int3(pos.xy, 0));
    Out2 r; r.a = o; r.b = o;
    return r;
}
Out2 PSMain2(float4 pos : SV_Position) {
    float4 c = PSMain(pos);
    Out2 r; r.a = c; r.b = c;
    return r;
}

Texture2D<float4> diffNew : register(t2);
Texture2D<float4> diffOld : register(t3);
float4 PSDiff(float4 pos : SV_Position) : SV_Target {
    int3 p = int3(int2(pos.xy), 0);
    if (all(diffNew.Load(p) == diffOld.Load(p))) discard;
    return float4(1, 1, 1, 1);
}

Texture2D<float> reduceIn : register(t4);
float4 PSReduce8(float4 pos : SV_Position) : SV_Target {
    int2 base = int2(pos.xy) * 8;
    float m = 0;
    [unroll] for (int y = 0; y < 8; y++) {
        [unroll] for (int x = 0; x < 8; x++) m = max(m, reduceIn.Load(int3(base + int2(x, y), 0)));
    }
    return float4(m, m, m, m);
}

cbuffer CTCB : register(b1) {
    float4 ctGate;
    float4 ctRough;
    int4   ctMode;
    int4   ctSize;
};

float4 PSCancel(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    float3 c[7];
    float  Y[7];
    float3 Cm = 0;
    float  A = 0, Lmin = 1e9, Lmax = -1e9;
    [unroll] for (int i = 0; i < 7; i++) {
        int2 q = int2(clamp(p.x + i - 3, 0, ctSize.x), p.y);
        float3 v = tex.Load(int3(q, 0)).rgb;
        if (ctMode.x != 0) v = SrgbToLin(v);
        c[i] = v;
        Y[i] = dot(v, LW);
        float3 C = v - Y[i];
        Cm += C;
        A += length(C);
        float L = pow(saturate(Y[i] * ctRough.z), 1.0 / 2.2);
        Lmin = min(Lmin, L);
        Lmax = max(Lmax, L);
    }
    Cm /= 7.0;
    A /= 7.0;
    float g = 1.0 - Ramp(ctGate.x, ctGate.y, length(Cm) / (A + 1e-4 / ctRough.z));
    g *= Ramp(ctGate.z, 2.0 * ctGate.z, Lmax - Lmin);
    if (g > 0.0) {
        float3 e0 = LinToSrgb(saturate(c[1] * ctRough.z)), e1 = LinToSrgb(saturate(c[2] * ctRough.z)),
               e2 = LinToSrgb(saturate(c[3] * ctRough.z)), e3 = LinToSrgb(saturate(c[4] * ctRough.z)),
               e4 = LinToSrgb(saturate(c[5] * ctRough.z));
        if (ctMode.z != 0) { e0 = e0.bgr; e1 = e1.bgr; e2 = e2.bgr; e3 = e3.bgr; e4 = e4.bgr; }
        float s[11] = {e0.b, e1.r, e1.g, e1.b, e2.r, e2.g, e2.b, e3.r, e3.g, e3.b, e4.r};
        float D1 = 0, D2 = 0;
        [unroll] for (int k = 1; k <= 9; k++) {
            D1 += abs(s[k] - s[k - 1]);
            D2 += abs(s[k + 1] - 2.0 * s[k] + s[k - 1]);
        }
        g *= 1.0 - Ramp(ctRough.x, ctRough.y, D2 / (D1 + 3e-3));
    }
    g *= ctGate.w;
    float3 o = lerp(c[3], Y[3].xxx, g);
    if (ctMode.y != 0) o = LinToSrgb(saturate(o));
    return float4(o, 1.0);
}

float  CtMax3(float3 v) { return max(v.r, max(v.g, v.b)); }
float3 CtPx(int2 p, int dx, int dy) {
    int2 q = int2(clamp(p.x + dx, 0, ctSize.x), clamp(p.y + dy, 0, ctSize.y));
    float3 v = tex.Load(int3(q, 0)).rgb;
    return ctMode.x != 0 ? SrgbToLin(v) : v;
}

struct CtLine {
    float3 bg, ink;
    float3 eDir;
    float  nInk;
    bool   valid;
};

CtLine CtEstimateLine(int2 p) {
    const int R = 7;
    const float kMatch = 2.5 / 255.0;
    float3 mn = 1e9, mx = -1e9, loPix = 0, hiPix = 0, sum = 0;
    float Ymin = 1e9, Ymax = -1e9;
    [loop] for (int j = -1; j <= 1; j++) {
        [loop] for (int i = -R; i <= R; i++) {
            float3 v = CtPx(p, i, j);
            float Yv = dot(v, LW);
            if (Yv < Ymin) { Ymin = Yv; loPix = v; }
            if (Yv > Ymax) { Ymax = Yv; hiPix = v; }
            mn = min(mn, v); mx = max(mx, v);
            sum += v;
        }
    }
    float3 up = float3(hiPix >= loPix);
    float3 lo = lerp(mx, mn, up), hi = lerp(mn, mx, up);
    float3 elo = LinToSrgb(lo), ehi = LinToSrgb(hi);
    float nLo = 0, nHi = 0;
    float3 sLo = 0, sHi = 0;
    [loop] for (int j2 = -1; j2 <= 1; j2++) {
        [loop] for (int i2 = -R; i2 <= R; i2++) {
            float3 v = CtPx(p, i2, j2);
            float3 e = LinToSrgb(v);
            if (CtMax3(abs(e - elo)) < kMatch) { nLo += 1; sLo += v; }
            if (CtMax3(abs(e - ehi)) < kMatch) { nHi += 1; sHi += v; }
        }
    }
    CtLine L;
    const bool bgLo = nLo >= nHi;
    const float nBg = bgLo ? nLo : nHi;
    L.nInk = bgLo ? nHi : nLo;
    L.bg = nBg > 0 ? (bgLo ? sLo / nLo : sHi / nHi) : (bgLo ? lo : hi);
    L.valid = nBg > 0;
    float3 D = sum / (3.0 * (2 * R + 1)) - L.bg;
    float dd = dot(D, D), s = 0;
    [loop] for (int i3 = -R; i3 <= R; i3++) s = max(s, dot(CtPx(p, i3, 0) - L.bg, D) / max(dd, 1e-12));
    float3 lim = D > 1e-6 ? (1.0 - L.bg) / max(D, 1e-6) : (D < -1e-6 ? L.bg / max(-D, 1e-6) : 1e9);
    s = min(s, min(lim.r, min(lim.g, lim.b)));
    float3 eInk = saturate(L.bg + s * D);
    L.eDir = eInk - L.bg;
    {
        float Yi = dot(eInk, LW);
        float3 C = eInk - Yi;
        float sig = 0.06 * s * sqrt(dd);
        eInk = Yi + C * saturate(1.0 - sig * sig / max(dot(C, C), 1e-12));
    }
    L.ink = eInk;
    if (L.nInk > 0) {
        float3 mInk = bgLo ? sHi / nHi : sLo / nLo;
        float3 dm = mInk - L.bg;
        float cosA = dot(dm, D) / max(sqrt(dot(dm, dm) * dd), 1e-12);
        if (L.nInk >= 2.0 || cosA > 0.990) L.ink = mInk;
        else L.nInk = 0;
    }
    if (dd <= 1e-10) { L.ink = bgLo ? hi : lo; L.eDir = L.ink - L.bg; }
    return L;
}

float3 CtTarget(float3 v, CtLine L, out float fit) {
    float Yb = dot(L.bg, LW), Yi = dot(L.ink, LW), Y = dot(v, LW);
    float d = Yi - Yb;
    float t = abs(d) > 1e-6 ? max((Y - Yb) / d, 0.0) : 0.0;
    float3 dv = L.ink - L.bg;
    float3 lim = dv > 1e-6 ? (1.0 - L.bg) / max(dv, 1e-6) : (dv < -1e-6 ? L.bg / max(-dv, 1e-6) : 1e9);
    float tMax = L.nInk > 0 ? 1.0 : max(min(lim.r, min(lim.g, lim.b)), 1.0);
    fit = 1.0 - Ramp(tMax, tMax * 1.05 + 0.01, t);
    t = min(t, tMax);
    return saturate(L.bg + t * dv);
}

float CtSeqRough(float3 t[5], float3 pok) {
    [unroll] for (int k = 0; k < 5; k++) {
        float3 tt = t[k];
        float prevB = k > 0 ? t[max(k - 1, 0)].b : tt.g, nextR = k < 4 ? t[min(k + 1, 4)].r : tt.g;
        if (pok.r == 0) tt.r = 0.5 * (prevB + tt.g);
        if (pok.g == 0) tt.g = 0.5 * (tt.r + tt.b);
        if (pok.b == 0) tt.b = 0.5 * (tt.g + nextR);
        t[k] = tt;
    }
    float s[11] = {t[0].b, t[1].r, t[1].g, t[1].b, t[2].r, t[2].g, t[2].b, t[3].r, t[3].g, t[3].b, t[4].r};
    float D1 = 0, D2 = 0;
    [unroll] for (int k2 = 1; k2 <= 9; k2++) {
        D1 += abs(s[k2] - s[k2 - 1]);
        D2 += abs(s[k2 + 1] - 2.0 * s[k2] + s[k2 - 1]);
    }
    return D2 / (D1 + 3e-3);
}

float CtSmoothness(float3 c[7], float3 lo, float3 hi, float3 eDir) {
    float3 elo = LinToSrgb(lo), ehi = LinToSrgb(hi);
    float3 den = ehi - elo;
    float3 ok = float3(abs(den) > 0.04);
    if (ok.r + ok.g + ok.b < 2.0) return 0.0;
    const float3 pok = ctMode.z != 0 ? ok.bgr : ok;
    float3 safeDen = lerp(float3(1, 1, 1), den, ok);
    float3 t[5];
    [unroll] for (int k = 0; k < 5; k++) {
        float3 tt = (LinToSrgb(c[k + 1]) - elo) / safeDen;
        t[k] = ctMode.z != 0 ? tt.bgr : tt;
    }
    float smooth = 1.0 - Ramp(ctRough.x, ctRough.y, CtSeqRough(t, pok));
    if (smooth < 1.0) {
        float3 lden = lerp(float3(1, 1, 1), hi - lo, ok);
        float3 u[5];
        [unroll] for (int k3 = 0; k3 < 5; k3++) {
            float3 tt = (c[k3 + 1] - lo) / lden;
            u[k3] = ctMode.z != 0 ? tt.bgr : tt;
        }
        const float3 dl = hi - lo;
        const float ddl = max(dot(dl, dl), 1e-12);
        float3 Pm = 0;
        float A = 0;
        [unroll] for (int k5 = 0; k5 < 7; k5++) {
            float3 e = c[k5] - lo;
            float3 P = e - dl * (dot(e, dl) / ddl);
            Pm += P;
            A += length(P);
        }
        float cancel = 1.0 - Ramp(0.5, 0.8, length(Pm / 7.0) / (A / 7.0 + 1e-4));
        smooth = max(smooth, (1.0 - Ramp(ctRough.x, ctRough.y, CtSeqRough(u, pok))) * cancel);
        float3 eok = float3(abs(eDir) > 0.01);
        if (smooth < 1.0 && eok.r + eok.g + eok.b >= 2.0) {
            const float3 epok = ctMode.z != 0 ? eok.bgr : eok;
            float3 eden = lerp(float3(1, 1, 1), eDir, eok);
            float3 bgE = dot(eDir, hi - lo) > 0 ? lo : hi;
            float3 w[5];
            [unroll] for (int k6 = 0; k6 < 5; k6++) {
                float3 tt = (c[k6 + 1] - bgE) / eden;
                w[k6] = ctMode.z != 0 ? tt.bgr : tt;
            }
            smooth = max(smooth, (1.0 - Ramp(ctRough.x, ctRough.y, CtSeqRough(w, epok))) * cancel);
        }
    }
    return smooth;
}

float CtSignVeto(float3 c[7], CtLine L) {
    float3 ok = float3(abs(L.eDir) > 0.01);
    if (ok.r + ok.b < 2.0) return 1.0;
    float3 a = (c[3] - L.bg) / lerp(float3(1, 1, 1), L.eDir, ok);
    float aLeft = ctMode.z != 0 ? a.b : a.r, aRight = ctMode.z != 0 ? a.r : a.b;
    float Yb = dot(L.bg, LW), d = dot(L.ink, LW) - Yb;
    if (abs(d) < 1e-6) return 1.0;
    float grad = 0.5 * (dot(c[4], LW) - dot(c[2], LW)) / d;
    float obs = aRight - aLeft, pred = (2.0 / 3.0) * grad;
    float nf = 2.0 / 255.0 / max(CtMax3(abs(LinToSrgb(L.ink) - LinToSrgb(L.bg))), 1e-3);
    if (obs * pred > 0.0 || abs(obs) < nf) return 1.0;
    return 1.0 - Ramp(2.0 * nf, 6.0 * nf, abs(pred));
}

float4 PSCancel2(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    float3 c[7];
    float Lmin = 1e9, Lmax = -1e9;
    [unroll] for (int i = 0; i < 7; i++) {
        c[i] = CtPx(p, i - 3, 0);
        float L = pow(saturate(dot(c[i], LW)), 1.0 / 2.2);
        Lmin = min(Lmin, L); Lmax = max(Lmax, L);
    }
    float3 v = c[3], o = v;
    float g = Ramp(ctGate.z, 2.0 * ctGate.z, Lmax - Lmin);
    if (g > 0.0) {
        CtLine L = CtEstimateLine(p);
        if (L.valid) {
            bool fdark = dot(L.ink, LW) < dot(L.bg, LW);
            float3 lo = fdark ? L.ink : L.bg, hi = fdark ? L.bg : L.ink;
            float fit;
            float3 t = CtTarget(v, L, fit);
            g *= CtSmoothness(c, lo, hi, L.eDir) * CtSignVeto(c, L) * fit * ctGate.w;
            o = lerp(v, t, g);
        }
    }
    if (ctMode.y != 0) o = LinToSrgb(saturate(o));
    return float4(o, 1.0);
}
)HLSL";
