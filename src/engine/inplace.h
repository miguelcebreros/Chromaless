#pragma once

#include <d3d11.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <cstring>
#include <vector>

#include "kernel.h"
#include "shader.h"

namespace inplace {

struct Settings {
    float off[3][2] = {{-0.22f, 0.50f}, {0.0f, 0.0f}, {0.27f, 0.52f}};
    float strength = 0.90f, strengthY = 1.0f, lumX = 0, lumY = 0;
    int flatSkip = 5, kernel = K_CATMULL, linear = 1, cleartype = 0, ctCancel = 1, woled = 0;
    bool useStrengthY = true;
    float ctQ0 = 0.50f, ctQ1 = 0.80f, ctLuma = 0.25f, ctRough0 = 1.00f, ctRough1 = 1.30f, ctAmount = 1.0f;
    int ctVersion = 2;
    float ct2Luma = 0.12f, ct2Rough0 = 1.20f, ct2Rough1 = 1.50f, ct2Snap = 0.20f, ct2Amount = 1.0f;
    int overlayTest = 0;
    bool bgr = false;
};

static inline bool SameSettings(const Settings& a, const Settings& b) {
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 2; j++)
            if (a.off[i][j] != b.off[i][j]) return false;
    return a.strength == b.strength && a.strengthY == b.strengthY && a.lumX == b.lumX && a.lumY == b.lumY &&
           a.flatSkip == b.flatSkip && a.kernel == b.kernel && a.linear == b.linear && a.cleartype == b.cleartype &&
           a.ctCancel == b.ctCancel && a.woled == b.woled && a.useStrengthY == b.useStrengthY && a.ctQ0 == b.ctQ0 &&
           a.ctQ1 == b.ctQ1 && a.ctLuma == b.ctLuma && a.ctRough0 == b.ctRough0 && a.ctRough1 == b.ctRough1 &&
           a.ctAmount == b.ctAmount && a.ctVersion == b.ctVersion && a.ct2Luma == b.ct2Luma && a.ct2Rough0 == b.ct2Rough0 &&
           a.ct2Rough1 == b.ct2Rough1 && a.ct2Snap == b.ct2Snap && a.ct2Amount == b.ct2Amount &&
           a.overlayTest == b.overlayTest && a.bgr == b.bgr;
}

struct Stats {
    bool ran = false, fullWrite = false, ctOn = false, lin = false;
    UINT rects = 0;
    UINT writeRects = 0;
    RECT writeBound{0, 0, 0, 0};
    UINT64 violations = (UINT64)-1;
    const char* skipped = nullptr;
    bool reuseEligible = false;
    bool sparse = false;
};

class StateBackup {
public:
    explicit StateBackup(ID3D11DeviceContext* c) : ctx(c) {
        ctx->IAGetPrimitiveTopology(&topo);
        ctx->IAGetInputLayout(&layout);
        ctx->VSGetShader(&vs, vsInst, &vsInstN);
        ctx->PSGetShader(&ps, psInst, &psInstN);
        ctx->GSGetShader(&gs, nullptr, nullptr);
        ctx->HSGetShader(&hs, nullptr, nullptr);
        ctx->DSGetShader(&ds, nullptr, nullptr);
        ctx->PSGetConstantBuffers(0, 5, psCb);
        ctx->PSGetShaderResources(0, 9, psSrv);
        ctx->VSGetConstantBuffers(3, 2, vsCb);
        ctx->VSGetShaderResources(9, 1, &vsSrv);
        ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, &dsv);
        ctx->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, D3D11_PS_CS_UAV_REGISTER_COUNT, uav);
        ctx->OMGetBlendState(&blend, blendFactor, &sampleMask);
        ctx->OMGetDepthStencilState(&depth, &stencilRef);
        ctx->RSGetState(&rs);
        vpN = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        ctx->RSGetViewports(&vpN, vp);
        scN = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        ctx->RSGetScissorRects(&scN, sc);
        ctx->GetPredication(&pred, &predValue);
    }
    ~StateBackup() {
        ctx->IASetPrimitiveTopology(topo);
        ctx->IASetInputLayout(layout);
        ctx->VSSetShader(vs, vsInst, vsInstN);
        ctx->PSSetShader(ps, psInst, psInstN);
        ctx->GSSetShader(gs, nullptr, 0);
        ctx->HSSetShader(hs, nullptr, 0);
        ctx->DSSetShader(ds, nullptr, 0);
        ctx->PSSetConstantBuffers(0, 5, psCb);
        ctx->PSSetShaderResources(0, 9, psSrv);
        ctx->VSSetConstantBuffers(3, 2, vsCb);
        ctx->VSSetShaderResources(9, 1, &vsSrv);
        ctx->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, dsv);
        for (UINT i = 0; i < D3D11_PS_CS_UAV_REGISTER_COUNT; i++) {
            if (!uav[i]) continue;
            UINT keepCounts[D3D11_PS_CS_UAV_REGISTER_COUNT];
            for (auto& k : keepCounts) k = (UINT)-1;
            ctx->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, nullptr, nullptr, i,
                                                           D3D11_PS_CS_UAV_REGISTER_COUNT - i, uav + i, keepCounts);
            break;
        }
        ctx->OMSetBlendState(blend, blendFactor, sampleMask);
        ctx->OMSetDepthStencilState(depth, stencilRef);
        ctx->RSSetState(rs);
        ctx->RSSetViewports(vpN, vp);
        ctx->RSSetScissorRects(scN, sc);
        ctx->SetPredication(pred, predValue);
        auto rel = [](IUnknown* u) { if (u) u->Release(); };
        rel(layout); rel(vs); rel(ps); rel(gs); rel(hs); rel(ds); rel(dsv); rel(blend); rel(depth); rel(rs); rel(pred);
        rel(vsSrv);
        for (auto* p : vsCb) rel(p);
        for (auto* p : uav) rel(p);
        for (UINT i = 0; i < vsInstN; i++) rel(vsInst[i]);
        for (UINT i = 0; i < psInstN; i++) rel(psInst[i]);
        for (auto* p : psCb) rel(p);
        for (auto* p : psSrv) rel(p);
        for (auto* p : rtv) rel(p);
    }
    StateBackup(const StateBackup&) = delete;
    StateBackup& operator=(const StateBackup&) = delete;

private:
    ID3D11DeviceContext* ctx;
    D3D11_PRIMITIVE_TOPOLOGY topo{};
    ID3D11InputLayout* layout = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11GeometryShader* gs = nullptr;
    ID3D11HullShader* hs = nullptr;
    ID3D11DomainShader* ds = nullptr;
    ID3D11ClassInstance* vsInst[256] = {};
    ID3D11ClassInstance* psInst[256] = {};
    UINT vsInstN = 256, psInstN = 256;
    ID3D11Buffer* psCb[5] = {};
    ID3D11Buffer* vsCb[2] = {};
    ID3D11ShaderResourceView* vsSrv = nullptr;
    ID3D11UnorderedAccessView* uav[D3D11_PS_CS_UAV_REGISTER_COUNT] = {};
    ID3D11ShaderResourceView* psSrv[9] = {};
    ID3D11RenderTargetView* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* dsv = nullptr;
    ID3D11BlendState* blend = nullptr;
    FLOAT blendFactor[4] = {};
    UINT sampleMask = 0;
    ID3D11DepthStencilState* depth = nullptr;
    UINT stencilRef = 0;
    ID3D11RasterizerState* rs = nullptr;
    D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    D3D11_RECT sc[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    UINT vpN = 0, scN = 0;
    ID3D11Predicate* pred = nullptr;
    BOOL predValue = FALSE;
};

template <class T>
struct Ref {
    T* p = nullptr;
    Ref() = default;
    Ref(const Ref&) = delete;
    Ref& operator=(const Ref&) = delete;
    Ref(Ref&& o) noexcept : p(o.p) { o.p = nullptr; }
    Ref& operator=(Ref&& o) noexcept { if (this != &o) { reset(); p = o.p; o.p = nullptr; } return *this; }
    ~Ref() { reset(); }
    void reset() { if (p) { p->Release(); p = nullptr; } }
    T** put() { reset(); return &p; }
    T* get() const { return p; }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

static inline DXGI_FORMAT TypelessOf(DXGI_FORMAT f) {
    switch (f) {
        case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS:
            return DXGI_FORMAT_B8G8R8A8_TYPELESS;
        case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_TYPELESS:
            return DXGI_FORMAT_R8G8B8A8_TYPELESS;
        case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R10G10B10A2_TYPELESS:
            return DXGI_FORMAT_R10G10B10A2_TYPELESS;
        case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R16G16B16A16_TYPELESS:
            return DXGI_FORMAT_R16G16B16A16_TYPELESS;
        default: return DXGI_FORMAT_UNKNOWN;
    }
}
static inline DXGI_FORMAT PlainOf(DXGI_FORMAT t) {
    switch (TypelessOf(t)) {
        case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
        default: return DXGI_FORMAT_UNKNOWN;
    }
}
static inline DXGI_FORMAT SrgbOf(DXGI_FORMAT t) {
    switch (TypelessOf(t)) {
        case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        default: return DXGI_FORMAT_UNKNOWN;
    }
}

class Corrector {
public:
    static constexpr int kReach = 12;
    static constexpr int kCtReach = 8;
    static constexpr int kMaxOut = 6;
    static constexpr UINT kMaxRects = 32;

    bool fullWrite = true;
    bool checkRects = true;
    bool reuseUnchanged = true;
    bool sparseTiles = true;
    static constexpr int kTile = 16;
    static constexpr UINT kMaxSparseRects = 32;

    bool Init(ID3D11Device* device, pD3DCompile compile) {
        Release();
        dev = device;
        dev->AddRef();
        auto make = [&](const char* entry, const char* target, ID3DBlob** out) {
            ID3DBlob* err = nullptr;
            HRESULT hr = compile(kShader, sizeof(kShader) - 1, "chromaless", nullptr, nullptr, entry, target,
                                 D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &err);
            if (err) err->Release();
            return SUCCEEDED(hr);
        };
        Ref<ID3DBlob> b;
        if (!make("VSMain", "vs_5_0", b.put()) || FAILED(dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, vs.put())))
            return false;
        struct { const char* e; Ref<ID3D11PixelShader>* s; } ps[] = {
            {"PSMain", &psMain}, {"PSCancel", &psCt1}, {"PSCancel2", &psCt2}, {"PSRawAdopt", &psAdopt}, {"PSRawCount", &psCount},
            {"PSRawDiff", &psDiff}, {"PSReuseOut", &psReuse}};
        for (auto& p : ps) {
            if (!make(p.e, "ps_5_0", b.put()) || FAILED(dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, p.s->put())))
                return false;
        }
        {
            sparseReady = make("VSTile", "vs_5_0", b.put()) &&
                          SUCCEEDED(dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, vsTile.put()));
            struct { const char* e; Ref<ID3D11PixelShader>* s; } sp[] = {{"PSClassify", &psClassify}, {"PSCopyPrev2", &psCopy2}, {"PSMain2", &psMain2}};
            for (auto& p : sp)
                sparseReady = sparseReady && make(p.e, "ps_5_0", b.put()) &&
                              SUCCEEDED(dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, p.s->put()));
        }
        D3D11_BUFFER_DESC bd{};
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        bd.ByteWidth = sizeof(CBData);
        if (FAILED(dev->CreateBuffer(&bd, nullptr, cb.put()))) return false;
        bd.ByteWidth = sizeof(CTData);
        if (FAILED(dev->CreateBuffer(&bd, nullptr, cbCt.put()))) return false;
        bd.ByteWidth = 16;
        if (FAILED(dev->CreateBuffer(&bd, nullptr, cbRaw.put()))) return false;
        if (FAILED(dev->CreateBuffer(&bd, nullptr, cbMode.put()))) sparseReady = false;
        bd.ByteWidth = sizeof(SparseCB);
        if (FAILED(dev->CreateBuffer(&bd, nullptr, cbSparse.put()))) sparseReady = false;
        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        rd.ScissorEnable = TRUE;
        if (FAILED(dev->CreateRasterizerState(&rd, rsScissor.put()))) return false;
        D3D11_BLEND_DESC bl{};
        bl.RenderTarget[0].RenderTargetWriteMask =
            D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
        if (FAILED(dev->CreateBlendState(&bl, blendOpaque.put()))) return false;
        D3D11_DEPTH_STENCIL_DESC dd{};
        if (FAILED(dev->CreateDepthStencilState(&dd, depthOff.put()))) return false;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        unsigned char zero = 0;
        D3D11_SUBRESOURCE_DATA init{&zero, 1, 0};
        if (FAILED(dev->CreateTexture2D(&td, &init, maskTex.put())) || FAILED(dev->CreateShaderResourceView(maskTex.get(), nullptr, maskSrv.put())))
            return false;
        for (auto& q : qCount) {
            D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION, 0};
            if (FAILED(dev->CreateQuery(&qd, q.q.put()))) return false;
        }
        for (auto& q : qReuse) {
            D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION, 0};
            if (FAILED(dev->CreateQuery(&qd, q.q.put()))) return false;
        }
        {
            D3D11_QUERY_DESC pd{D3D11_QUERY_OCCLUSION_PREDICATE, 0};
            if (FAILED(dev->CreatePredicate(&pd, pred.put()))) pred.reset();
        }
        return true;
    }

    void Reset() {
        for (auto& o : outs) o = OutSlot{};
        prevOut = -1;
        haveShadow = false;
        ctValid = false;
    }

    void Release() {
        Reset();
        ReleaseSized();
        vs.reset(); psMain.reset(); psCt1.reset(); psCt2.reset(); psAdopt.reset(); psCount.reset();
        psDiff.reset(); psReuse.reset(); pred.reset();
        vsTile.reset(); psClassify.reset(); psCopy2.reset(); psMain2.reset(); cbSparse.reset(); cbMode.reset();
        sparseReady = false;
        for (auto& q : qReuse) q = Query{};
        cb.reset(); cbCt.reset(); cbRaw.reset(); rsScissor.reset(); blendOpaque.reset(); depthOff.reset();
        maskTex.reset(); maskSrv.reset();
        for (auto& q : qCount) q = Query{};
        if (dev) { dev->Release(); dev = nullptr; }
    }
    ~Corrector() { Release(); }

    Stats Process(ID3D11DeviceContext* ctx, ID3D11Texture2D* backBuffer, const RECT* dirty, UINT nDirty, bool allDirty,
                  const Settings& s) {
        Stats st;
        st.rects = nDirty;
        D3D11_TEXTURE2D_DESC bd;
        backBuffer->GetDesc(&bd);
        if (bd.SampleDesc.Count != 1 || bd.ArraySize != 1 || !(bd.BindFlags & D3D11_BIND_RENDER_TARGET)) {
            st.skipped = "back buffer is multisampled, an array, or not a render target";
            return st;
        }
        DXGI_FORMAT fam = TypelessOf(bd.Format);
        if (fam == DXGI_FORMAT_UNKNOWN) { st.skipped = "unsupported back-buffer format"; return st; }
        if (!EnsureSized(bd.Width, bd.Height, fam)) { st.skipped = "could not create working textures"; return st; }
        StateBackup keep(ctx);
        PollViolations(ctx, st);
        PollReuse(ctx);
        PollSparse(ctx, st);
        if (!haveSettings || !SameSettings(s, lastSettings)) {
            for (auto& o : outs) { o.accAll = true; o.acc.clear(); }
            ctValid = false;
            lastSettings = s;
            haveSettings = true;
        }

        OutSlot* slot = SlotFor(backBuffer);
        if (!slot) { st.skipped = "could not track back buffer"; return st; }
        const bool scrgb = fam == DXGI_FORMAT_R16G16B16A16_TYPELESS;
        const bool lin = s.linear && SrgbOf(fam) != DXGI_FORMAT_UNKNOWN;
        const bool bbTypedSrgb = bd.Format == SrgbOf(fam) && bd.Format != DXGI_FORMAT_UNKNOWN;
        if (bbTypedSrgb && !lin) { st.skipped = "sRGB back buffer with linear light off is not supported"; return st; }
        const bool srgbRtv = bbTypedSrgb || (lin && slot->srgbRtv);
        ID3D11RenderTargetView* bbRtv = (lin && slot->srgbRtv) ? slot->srgbRtv.get() : slot->rtv.get();

        const bool everything = allDirty || !haveShadow || !slot->valid;

        D3D11_VIEWPORT vp{0, 0, (float)W, (float)H, 0, 1};
        ctx->RSSetViewports(1, &vp);
        ctx->RSSetState(rsScissor.get());
        ctx->OMSetBlendState(blendOpaque.get(), nullptr, 0xffffffff);
        ctx->OMSetDepthStencilState(depthOff.get(), 0);
        ctx->SetPredication(nullptr, FALSE);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->IASetInputLayout(nullptr);
        ctx->VSSetShader(vs.get(), nullptr, 0);
        ctx->GSSetShader(nullptr, nullptr, 0);
        ctx->HSSetShader(nullptr, nullptr, 0);
        ctx->DSSetShader(nullptr, nullptr, 0);
        D3D11_RECT full{0, 0, (LONG)W, (LONG)H};

        OutSlot* prev = prevOut >= 0 ? &outs[prevOut] : nullptr;

        const bool ctOn = s.ctCancel && s.woled && fam == DXGI_FORMAT_B8G8R8A8_TYPELESS && s.overlayTest == 0;

        if (sparseTiles && sparseReady && sizedSparse && checkRects && !fullWrite && !everything && slot->valid && !slot->accAll &&
            prev && prev != slot && prev->valid && !bbTypedSrgb && nDirty <= kMaxSparseRects && slot->slotRtv &&
            (!(lin && slot->srgbRtv) || slot->slotSrgbRtv) && (!ctOn || ctValid))
            return ProcessSparse(ctx, backBuffer, dirty, nDirty, s, st, slot, prev, ctOn, lin, scrgb, srgbRtv, bbRtv);

        if (checkRects && !everything) ctx->CopyResource(cur.get(), backBuffer);

        const bool reuse = reuseUnchanged && pred && checkRects && !everything && !fullWrite && slot->valid &&
                           !slot->accAll && prev && prev->valid && !bbTypedSrgb && (!ctOn || ctValid);
        st.reuseEligible = reuse;
        int rflags[4] = {slot->valid ? 1 : 0, (prev && prev != slot && prev->valid) ? 1 : 0, 0, 0};
        if (reuse) {
            Upload(ctx, cbRaw.get(), rflags, 16);
            ID3D11Buffer* b2 = cbRaw.get();
            ctx->PSSetConstantBuffers(2, 1, &b2);
            ID3D11ShaderResourceView* v[4] = {curSrv.get(), slot->outSrv.get(), rflags[1] ? prev->outSrv.get() : nullptr, shadowSrv.get()};
            ctx->PSSetShaderResources(5, 4, v);
            ctx->OMSetRenderTargets(0, nullptr, nullptr);
            Query& qr = qReuse[qReuseNext];
            const bool stat = !qr.pending;
            if (stat) ctx->Begin(qr.q.get());
            ctx->Begin(pred.get());
            ctx->PSSetShader(psDiff.get(), nullptr, 0);
            for (UINT i = 0; i < nDirty; i++) {
                RECT r = Clip(dirty[i]);
                if (r.right <= r.left || r.bottom <= r.top) continue;
                D3D11_RECT sr{r.left, r.top, r.right, r.bottom};
                ctx->RSSetScissorRects(1, &sr);
                ctx->Draw(3, 0);
            }
            ctx->PSSetShader(psCount.get(), nullptr, 0);
            ctx->RSSetScissorRects(1, &full);
            ctx->Draw(3, 0);
            ctx->End(pred.get());
            if (stat) { ctx->End(qr.q.get()); qr.pending = true; qReuseNext = (qReuseNext + 1) % kQueries; }
            ID3D11ShaderResourceView* none[4] = {};
            ctx->PSSetShaderResources(5, 4, none);
            ctx->SetPredication(pred.get(), FALSE);
        }

        D3D11_BOX box{0, 0, 0, 0, 0, 1};
        if (everything) {
            ctx->CopyResource(shadow.get(), backBuffer);
        } else {
            for (UINT i = 0; i < nDirty; i++) {
                RECT r = Clip(dirty[i]);
                if (r.right <= r.left || r.bottom <= r.top) continue;
                box.left = r.left; box.top = r.top; box.right = r.right; box.bottom = r.bottom;
                ctx->CopySubresourceRegion(shadow.get(), 0, r.left, r.top, 0, backBuffer, 0, &box);
            }
        }
        haveShadow = true;

        bool adopted = false;
        if (checkRects && !everything) {
            int flags[4] = {slot->valid ? 1 : 0, (prev && prev != slot && prev->valid) ? 1 : 0, 0, 0};
            D3D11_MAPPED_SUBRESOURCE m;
            if (SUCCEEDED(ctx->Map(cbRaw.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { memcpy(m.pData, flags, 16); ctx->Unmap(cbRaw.get(), 0); }
            ID3D11Buffer* b2 = cbRaw.get();
            ctx->PSSetConstantBuffers(2, 1, &b2);
            ID3D11ShaderResourceView* v[4] = {curSrv.get(), slot->outSrv.get(), flags[1] ? prev->outSrv.get() : nullptr, shadowSrv.get()};
            ctx->PSSetShaderResources(5, 4, v);
            ctx->RSSetScissorRects(1, &full);
            Query& q = qCount[qNext];
            if (!q.pending) {
                ctx->OMSetRenderTargets(0, nullptr, nullptr);
                ctx->PSSetShader(psCount.get(), nullptr, 0);
                ctx->Begin(q.q.get());
                ctx->Draw(3, 0);
                ctx->End(q.q.get());
                q.pending = true;
                countIssued++;
                qNext = (qNext + 1) % kQueries;
            }
            ID3D11ShaderResourceView* noShadow = nullptr;
            ctx->PSSetShaderResources(8, 1, &noShadow);
            ID3D11RenderTargetView* srt = shadowRtv.get();
            ctx->OMSetRenderTargets(1, &srt, nullptr);
            ctx->PSSetShader(psAdopt.get(), nullptr, 0);
            ctx->Draw(3, 0);
            ID3D11ShaderResourceView* none[4] = {};
            ctx->PSSetShaderResources(5, 4, none);
            ctx->OMSetRenderTargets(0, nullptr, nullptr);
            adopted = true;
        }

        const int reach = kReach;

        for (auto& o : outs) if (o.tex) AddRects(o.acc, o.accAll, dirty, nDirty, everything);
        bool writeAll = fullWrite || !adopted || everything || slot->accAll || !slot->valid;
        std::vector<D3D11_RECT> wr, cr;
        if (!writeAll) {
            Grow(slot->acc, reach, wr);
            if (wr.size() > kMaxRects) wr.assign(1, Bound(wr));
        }
        if (writeAll) wr.assign(1, full);
        if (!ctValid || everything || fullWrite) cr.assign(1, full);
        else {
            std::vector<RECT> d0(dirty, dirty + nDirty);
            Grow(d0, kCtReach, cr);
            if (cr.size() > kMaxRects) cr.assign(1, Bound(cr));
        }
        st.fullWrite = writeAll;
        st.writeRects = writeAll ? 0 : (UINT)wr.size();
        { const D3D11_RECT b = Bound(wr); st.writeBound = RECT{b.left, b.top, b.right, b.bottom}; }

        st.ctOn = ctOn;
        st.lin = lin;
        ID3D11ShaderResourceView* src = lin ? shadowSrgbSrv.get() : shadowSrv.get();
        if (!wr.empty()) {
            if (ctOn) {
                UploadCt(ctx, s, lin);
                ID3D11RenderTargetView* crt = ctRtv.get();
                ctx->OMSetRenderTargets(1, &crt, nullptr);
                ctx->PSSetShader(s.ctVersion == 2 ? psCt2.get() : psCt1.get(), nullptr, 0);
                ctx->PSSetShaderResources(0, 1, &src);
                for (auto& r : cr) { ctx->RSSetScissorRects(1, &r); ctx->Draw(3, 0); }
                ID3D11ShaderResourceView* none = nullptr;
                ctx->PSSetShaderResources(0, 1, &none);
                src = ctSrv.get();
                ctValid = true;
            } else {
                ctValid = false;
            }
            CBData d = UploadMain(ctx, s, ctOn, lin, scrgb, srgbRtv);
            ctx->OMSetRenderTargets(1, &bbRtv, nullptr);
            ctx->PSSetShader(psMain.get(), nullptr, 0);
            ID3D11ShaderResourceView* svs[2] = {src, maskSrv.get()};
            ctx->PSSetShaderResources(0, 2, svs);
            for (auto& r : wr) { ctx->RSSetScissorRects(1, &r); ctx->Draw(3, 0); }
            if (!writeAll) {
                d.size[2] = 2;
                Upload(ctx, cb.get(), &d, sizeof d);
                int flags[4] = {slot->valid ? 1 : 0, (prev && prev != slot && prev->valid) ? 1 : 0, 0, 0};
                Upload(ctx, cbRaw.get(), flags, 16);
                ID3D11Buffer* b2 = cbRaw.get();
                ctx->PSSetConstantBuffers(2, 1, &b2);
                ID3D11ShaderResourceView* rv[3] = {curSrv.get(), slot->outSrv.get(), flags[1] ? prev->outSrv.get() : nullptr};
                ctx->PSSetShaderResources(5, 3, rv);
                ctx->RSSetScissorRects(1, &full);
                ctx->Draw(3, 0);
                ID3D11ShaderResourceView* none3[3] = {};
                ctx->PSSetShaderResources(5, 3, none3);
            }
            ID3D11ShaderResourceView* none2[2] = {};
            ctx->PSSetShaderResources(0, 2, none2);
            ctx->OMSetRenderTargets(0, nullptr, nullptr);
        }

        if (reuse) {
            ctx->SetPredication(pred.get(), TRUE);
            Upload(ctx, cbRaw.get(), rflags, 16);
            ID3D11Buffer* b2 = cbRaw.get();
            ctx->PSSetConstantBuffers(2, 1, &b2);
            ID3D11ShaderResourceView* v[3] = {curSrv.get(), slot->outSrv.get(), prev->outSrv.get()};
            ctx->PSSetShaderResources(5, 3, v);
            ID3D11RenderTargetView* rt = slot->rtv.get();
            ctx->OMSetRenderTargets(1, &rt, nullptr);
            ctx->OMSetBlendState(blendOpaque.get(), nullptr, 0xffffffff);
            ctx->RSSetScissorRects(1, &full);
            ctx->PSSetShader(psReuse.get(), nullptr, 0);
            ctx->Draw(3, 0);
            ID3D11ShaderResourceView* none[3] = {};
            ctx->PSSetShaderResources(5, 3, none);
            ctx->OMSetRenderTargets(0, nullptr, nullptr);
            ctx->SetPredication(nullptr, FALSE);
        }

        ctx->CopyResource(slot->tex.get(), backBuffer);
        slot->valid = true;
        slot->acc.clear();
        slot->accAll = false;
        prevOut = (int)(slot - outs);
        st.ran = true;
        return st;
    }

    static void PackMain(const Settings& s, bool ctOn, bool lin, bool scrgb, CBData& d) {
        const float lumX = s.woled ? s.lumX : 0.0f, lumY = s.woled ? s.lumY : 0.0f;
        for (int ch = 0; ch < 3; ch++) {
            float ct = 0;
            if (s.cleartype && !ctOn && ch != 1) ct = ((ch == 0) != s.bgr) ? -1.0f / 3 : 1.0f / 3;
            ChannelTaps((s.off[ch][0] - ct) * s.strength + lumX, s.kernel, d.base[ch][0], d.wx[ch]);
            ChannelTaps(s.off[ch][1] * (s.useStrengthY ? s.strengthY : s.strength) + lumY, s.kernel, d.base[ch][1], d.wy[ch]);
        }
        d.tile[0] = 1 << 20;
        d.tile[1] = scrgb ? 1 : 0;
        d.tile[2] = s.overlayTest;
        d.tile[3] = (s.flatSkip > 0 && !ctOn && !scrgb) ? (lin ? s.flatSkip : -s.flatSkip) : 0;
    }

    UINT64 TotalViolations() const { return violationsTotal; }
    UINT64 FramesSparse() const { return framesSparse; }
    UINT64 FramesReused() const { return framesReused; }
    UINT64 FramesRecomputed() const { return framesRecomputed; }
    UINT Width() const { return W; }
    UINT Height() const { return H; }

private:
    struct OutSlot {
        ID3D11Texture2D* key = nullptr;
        Ref<ID3D11Texture2D> tex;
        Ref<ID3D11ShaderResourceView> outSrv;
        Ref<ID3D11RenderTargetView> rtv, srgbRtv;
        Ref<ID3D11ShaderResourceView> bbSrv;
        Ref<ID3D11RenderTargetView> slotRtv, slotSrgbRtv;
        bool valid = false;
        bool accAll = true;
        std::vector<RECT> acc;
        unsigned lastUse = 0;
    };
    struct Query { Ref<ID3D11Query> q; bool pending = false; };
    static constexpr int kQueries = 4;

    struct alignas(16) SparseCB { int info[4]; int rect[kMaxSparseRects][4]; };

    void UploadCt(ID3D11DeviceContext* ctx, const Settings& s, bool lin) {
        CTData t{};
        if (s.ctVersion == 2) {
            t.gate[2] = s.ct2Luma; t.gate[3] = s.ct2Amount;
            t.rough[0] = s.ct2Rough0; t.rough[1] = s.ct2Rough1; t.rough[2] = 1.0f; t.rough[3] = s.ct2Snap;
        } else {
            t.gate[0] = s.ctQ0; t.gate[1] = s.ctQ1; t.gate[2] = s.ctLuma; t.gate[3] = s.ctAmount;
            t.rough[0] = s.ctRough0; t.rough[1] = s.ctRough1; t.rough[2] = 1.0f;
        }
        t.mode[0] = t.mode[1] = lin ? 0 : 1;
        t.mode[2] = s.bgr ? 1 : 0;
        t.size[0] = (int)W - 1; t.size[1] = (int)H - 1;
        Upload(ctx, cbCt.get(), &t, sizeof t);
        ID3D11Buffer* b1 = cbCt.get();
        ctx->PSSetConstantBuffers(1, 1, &b1);
    }
    CBData UploadMain(ID3D11DeviceContext* ctx, const Settings& s, bool ctOn, bool lin, bool scrgb, bool srgbRtv) {
        CBData d{};
        PackMain(s, ctOn, lin, scrgb, d);
        d.size[0] = (int)W - 1;
        d.size[1] = (int)H - 1;
        d.size[2] = 1;
        d.size[3] = (lin && !srgbRtv) ? 1 : 0;
        Upload(ctx, cb.get(), &d, sizeof d);
        ID3D11Buffer* b0 = cb.get();
        ctx->PSSetConstantBuffers(0, 1, &b0);
        return d;
    }

    Stats ProcessSparse(ID3D11DeviceContext* ctx, ID3D11Texture2D* backBuffer, const RECT* dirty, UINT nDirty, const Settings& s,
                        Stats st, OutSlot* slot, OutSlot* prev, bool ctOn, bool lin, bool scrgb, bool srgbRtv,
                        ID3D11RenderTargetView* bbRtv) {
        const D3D11_RECT full{0, 0, (LONG)W, (LONG)H};
        for (auto& o : outs) if (o.tex) AddRects(o.acc, o.accAll, dirty, nDirty, false);
        std::vector<D3D11_RECT> wr;
        Grow(slot->acc, kReach, wr);
        if (wr.size() > kMaxRects) wr.assign(1, Bound(wr));
        st.sparse = true;
        st.fullWrite = false;
        st.writeRects = (UINT)wr.size();
        if (!wr.empty()) { const D3D11_RECT b = Bound(wr); st.writeBound = RECT{b.left, b.top, b.right, b.bottom}; }
        st.ctOn = ctOn;
        st.lin = lin;

        ID3D11ShaderResourceView* src = slot->bbSrv.get();
        if (!src) { ctx->CopyResource(cur.get(), backBuffer); src = curSrv.get(); }
        const UINT zeros[4] = {};
        ctx->ClearUnorderedAccessViewUint(tileUav.get(), zeros);
        ctx->ClearUnorderedAccessViewUint(cntUav.get(), zeros);
        SparseCB sc{};
        sc.info[0] = kTile; sc.info[1] = (int)TW; sc.info[2] = (int)TH;
        int n = 0;
        for (UINT i = 0; i < nDirty; i++) {
            RECT r = Clip(dirty[i]);
            if (r.right <= r.left || r.bottom <= r.top) continue;
            sc.rect[n][0] = r.left; sc.rect[n][1] = r.top; sc.rect[n][2] = r.right; sc.rect[n][3] = r.bottom;
            n++;
        }
        sc.info[3] = n;
        Upload(ctx, cbSparse.get(), &sc, sizeof sc);
        const int flags[4] = {1, 1, 0, 0};
        Upload(ctx, cbRaw.get(), flags, 16);
        ID3D11Buffer* cbs[3] = {cbRaw.get(), cbSparse.get(), cbMode.get()};
        ctx->PSSetConstantBuffers(2, 2, cbs);
        ctx->VSSetConstantBuffers(3, 2, cbs + 1);
        {
            ID3D11ShaderResourceView* v[4] = {src, slot->outSrv.get(), prev->outSrv.get(), shadowSrv.get()};
            ctx->PSSetShaderResources(5, 4, v);
            ID3D11UnorderedAccessView* u[2] = {tileUav.get(), cntUav.get()};
            const UINT keepCounts[2] = {(UINT)-1, (UINT)-1};
            ctx->OMSetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, 2, u, keepCounts);
            ctx->RSSetScissorRects(1, &full);
            ctx->VSSetShader(vs.get(), nullptr, 0);
            ctx->PSSetShader(psClassify.get(), nullptr, 0);
            Query& qr = qReuse[qReuseNext];
            const bool stat = !qr.pending;
            if (stat) ctx->Begin(qr.q.get());
            if (pred) ctx->Begin(pred.get());
            ctx->Draw(3, 0);
            if (pred) ctx->End(pred.get());
            if (stat) { ctx->End(qr.q.get()); qr.pending = true; qReuseNext = (qReuseNext + 1) % kQueries; }
            ID3D11UnorderedAccessView* nu[2] = {};
            ctx->OMSetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, 2, nu, keepCounts);
            ID3D11ShaderResourceView* none[4] = {};
            ctx->PSSetShaderResources(5, 4, none);
            Stage& g = cntStage[cntNext];
            if (!g.pending) { ctx->CopyResource(g.buf.get(), cntBuf.get()); g.pending = true; countIssued++; cntNext = (cntNext + 1) % kQueries; }
        }

        D3D11_BOX box{0, 0, 0, 0, 0, 1};
        for (UINT i = 0; i < nDirty; i++) {
            RECT r = Clip(dirty[i]);
            if (r.right <= r.left || r.bottom <= r.top) continue;
            box.left = r.left; box.top = r.top; box.right = r.right; box.bottom = r.bottom;
            ctx->CopySubresourceRegion(shadow.get(), 0, r.left, r.top, 0, backBuffer, 0, &box);
        }

        ID3D11ShaderResourceView* ts = tileSrv.get();
        ctx->VSSetShaderResources(9, 1, &ts);
        ctx->RSSetScissorRects(1, &full);
        auto tiles = [&](int bits, int grow) {
            const int m[4] = {bits, grow, (int)W, (int)H};
            Upload(ctx, cbMode.get(), m, 16);
            ctx->VSSetShader(vsTile.get(), nullptr, 0);
            ctx->DrawInstanced(6, TW * TH, 0, 0);
        };

        auto changedOnly = [&](bool on) { if (pred) ctx->SetPredication(on ? pred.get() : nullptr, FALSE); };
        changedOnly(true);
        {
            ID3D11ShaderResourceView* v[3] = {src, slot->outSrv.get(), prev->outSrv.get()};
            ctx->PSSetShaderResources(5, 3, v);
            ID3D11RenderTargetView* rt = shadowRtv.get();
            ctx->OMSetRenderTargets(1, &rt, nullptr);
            ctx->PSSetShader(psAdopt.get(), nullptr, 0);
            tiles(4, 0);
            ID3D11ShaderResourceView* none[3] = {};
            ctx->PSSetShaderResources(5, 3, none);
            ctx->OMSetRenderTargets(0, nullptr, nullptr);
        }

        ID3D11ShaderResourceView* msrc = lin ? shadowSrgbSrv.get() : shadowSrv.get();
        if (ctOn) {
            UploadCt(ctx, s, lin);
            ID3D11RenderTargetView* rt = ctRtv.get();
            ctx->OMSetRenderTargets(1, &rt, nullptr);
            ctx->PSSetShader(s.ctVersion == 2 ? psCt2.get() : psCt1.get(), nullptr, 0);
            ctx->PSSetShaderResources(0, 1, &msrc);
            tiles(1, 1);
            ID3D11ShaderResourceView* none = nullptr;
            ctx->PSSetShaderResources(0, 1, &none);
            msrc = ctSrv.get();
        }
        changedOnly(false);
        ctValid = ctOn;

        {
            ID3D11RenderTargetView* rt[2] = {slot->rtv.get(), slot->slotRtv.get()};
            ctx->OMSetRenderTargets(2, rt, nullptr);
            ID3D11ShaderResourceView* pv = prev->outSrv.get();
            ctx->PSSetShaderResources(7, 1, &pv);
            ctx->PSSetShader(psCopy2.get(), nullptr, 0);
            ctx->VSSetShader(vs.get(), nullptr, 0);
            for (auto& r : wr) { ctx->RSSetScissorRects(1, &r); ctx->Draw(3, 0); }
            ctx->RSSetScissorRects(1, &full);
            tiles(2, 0);
            ID3D11ShaderResourceView* none = nullptr;
            ctx->PSSetShaderResources(7, 1, &none);
        }

        changedOnly(true);
        {
            UploadMain(ctx, s, ctOn, lin, scrgb, srgbRtv);
            ID3D11RenderTargetView* rt[2] = {bbRtv, (lin && slot->srgbRtv) ? slot->slotSrgbRtv.get() : slot->slotRtv.get()};
            ctx->OMSetRenderTargets(2, rt, nullptr);
            ID3D11ShaderResourceView* sv[2] = {msrc, maskSrv.get()};
            ctx->PSSetShaderResources(0, 2, sv);
            ctx->PSSetShader(psMain2.get(), nullptr, 0);
            tiles(1, 1);
            ID3D11ShaderResourceView* none[2] = {};
            ctx->PSSetShaderResources(0, 2, none);
            ctx->OMSetRenderTargets(0, nullptr, nullptr);
        }
        changedOnly(false);
        ID3D11ShaderResourceView* nts = nullptr;
        ctx->VSSetShaderResources(9, 1, &nts);

        slot->valid = true;
        slot->acc.clear();
        slot->accAll = false;
        prevOut = (int)(slot - outs);
        framesSparse++;
        st.ran = true;
        return st;
    }

    ID3D11Device* dev = nullptr;
    Ref<ID3D11VertexShader> vs;
    Ref<ID3D11PixelShader> psMain, psCt1, psCt2, psAdopt, psCount, psDiff, psReuse;
    Ref<ID3D11Predicate> pred;
    Ref<ID3D11VertexShader> vsTile;
    Ref<ID3D11PixelShader> psClassify, psCopy2, psMain2;
    Ref<ID3D11Buffer> cbSparse, cbMode;
    bool sparseReady = false;
    bool sizedSparse = false;
    UINT TW = 0, TH = 0;
    Ref<ID3D11Texture2D> tileTex;
    Ref<ID3D11UnorderedAccessView> tileUav;
    Ref<ID3D11ShaderResourceView> tileSrv;
    Ref<ID3D11Buffer> cntBuf;
    Ref<ID3D11UnorderedAccessView> cntUav;
    struct Stage { Ref<ID3D11Buffer> buf; bool pending = false; };
    Stage cntStage[4];
    int cntNext = 0;
    UINT64 framesSparse = 0;
    Query qReuse[kQueries];
    int qReuseNext = 0;
    UINT64 framesReused = 0, framesRecomputed = 0;
public:
    UINT64 countIssued = 0, countDone = 0;
private:
    Ref<ID3D11Buffer> cb, cbCt, cbRaw;
    Ref<ID3D11RasterizerState> rsScissor;
    Ref<ID3D11BlendState> blendOpaque;
    Ref<ID3D11DepthStencilState> depthOff;
    Ref<ID3D11Texture2D> maskTex;
    Ref<ID3D11ShaderResourceView> maskSrv;
    Query qCount[kQueries];
    int qNext = 0;

    UINT W = 0, H = 0;
    DXGI_FORMAT family = DXGI_FORMAT_UNKNOWN;
    Ref<ID3D11Texture2D> shadow, cur, ctTex;
    Ref<ID3D11ShaderResourceView> shadowSrv, shadowSrgbSrv, curSrv, ctSrv;
    Ref<ID3D11RenderTargetView> shadowRtv, ctRtv;
    bool haveShadow = false;
    bool ctValid = false;
    Settings lastSettings{};
    bool haveSettings = false;
    OutSlot outs[kMaxOut];
    int prevOut = -1;
    unsigned useClock = 0;
    UINT64 violationsTotal = 0;

    void ReleaseSized() {
        tileTex.reset(); tileUav.reset(); tileSrv.reset(); cntBuf.reset(); cntUav.reset();
        for (auto& g : cntStage) g = Stage{};
        sizedSparse = false;
        TW = TH = 0;
        shadow.reset(); cur.reset(); ctTex.reset();
        shadowSrv.reset(); shadowSrgbSrv.reset(); curSrv.reset(); ctSrv.reset(); shadowRtv.reset(); ctRtv.reset();
        for (auto& o : outs) o = OutSlot{};
        prevOut = -1;
        haveShadow = false;
        ctValid = false;
        W = H = 0;
        family = DXGI_FORMAT_UNKNOWN;
    }

    bool MakeTex(DXGI_FORMAT f, UINT bind, Ref<ID3D11Texture2D>& t) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = W; td.Height = H; td.MipLevels = td.ArraySize = 1; td.SampleDesc.Count = 1;
        td.Format = f;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = bind;
        return SUCCEEDED(dev->CreateTexture2D(&td, nullptr, t.put()));
    }
    bool Srv(ID3D11Texture2D* t, DXGI_FORMAT f, Ref<ID3D11ShaderResourceView>& v) {
        D3D11_SHADER_RESOURCE_VIEW_DESC d{};
        d.Format = f;
        d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        d.Texture2D.MipLevels = 1;
        return SUCCEEDED(dev->CreateShaderResourceView(t, &d, v.put()));
    }
    bool Rtv(ID3D11Texture2D* t, DXGI_FORMAT f, Ref<ID3D11RenderTargetView>& v) {
        D3D11_RENDER_TARGET_VIEW_DESC d{};
        d.Format = f;
        d.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        return SUCCEEDED(dev->CreateRenderTargetView(t, &d, v.put()));
    }

    bool EnsureSized(UINT w, UINT h, DXGI_FORMAT fam) {
        if (w == W && h == H && fam == family && shadow) return true;
        ReleaseSized();
        W = w; H = h; family = fam;
        const UINT srvRt = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        if (!MakeTex(fam, srvRt, shadow) || !Srv(shadow.get(), PlainOf(fam), shadowSrv) || !Rtv(shadow.get(), PlainOf(fam), shadowRtv) ||
            !MakeTex(fam, D3D11_BIND_SHADER_RESOURCE, cur) || !Srv(cur.get(), PlainOf(fam), curSrv) ||
            !MakeTex(DXGI_FORMAT_R16G16B16A16_FLOAT, srvRt, ctTex) || !Srv(ctTex.get(), DXGI_FORMAT_R16G16B16A16_FLOAT, ctSrv) ||
            !Rtv(ctTex.get(), DXGI_FORMAT_R16G16B16A16_FLOAT, ctRtv)) {
            ReleaseSized();
            return false;
        }
        if (SrgbOf(fam) != DXGI_FORMAT_UNKNOWN) Srv(shadow.get(), SrgbOf(fam), shadowSrgbSrv);
        sizedSparse = EnsureSparse();
        return true;
    }

    bool EnsureSparse() {
        TW = (W + kTile - 1) / kTile;
        TH = (H + kTile - 1) / kTile;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = TW; td.Height = TH; td.MipLevels = td.ArraySize = 1; td.SampleDesc.Count = 1;
        td.Format = DXGI_FORMAT_R32_UINT;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, tileTex.put())) || FAILED(dev->CreateUnorderedAccessView(tileTex.get(), nullptr, tileUav.put())) ||
            FAILED(dev->CreateShaderResourceView(tileTex.get(), nullptr, tileSrv.put())))
            return false;
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = 16;
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        if (FAILED(dev->CreateBuffer(&bd, nullptr, cntBuf.put()))) return false;
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
        ud.Format = DXGI_FORMAT_R32_TYPELESS;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = 4;
        ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        if (FAILED(dev->CreateUnorderedAccessView(cntBuf.get(), &ud, cntUav.put()))) return false;
        D3D11_BUFFER_DESC sd{};
        sd.ByteWidth = 16;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        for (auto& g : cntStage)
            if (FAILED(dev->CreateBuffer(&sd, nullptr, g.buf.put()))) return false;
        return true;
    }

    OutSlot* SlotFor(ID3D11Texture2D* bb) {
        useClock++;
        OutSlot* victim = &outs[0];
        for (auto& o : outs) {
            if (o.key == bb && o.tex) { o.lastUse = useClock; return &o; }
            if (!o.tex) victim = &o;
            else if (victim->tex && o.lastUse < victim->lastUse) victim = &o;
        }
        if (prevOut >= 0 && victim == &outs[prevOut]) prevOut = -1;
        *victim = OutSlot{};
        victim->key = bb;
        victim->lastUse = useClock;
        D3D11_TEXTURE2D_DESC bd;
        bb->GetDesc(&bd);
        DXGI_FORMAT rtvFmt = (bd.Format == TypelessOf(bd.Format)) ? PlainOf(bd.Format) : bd.Format;
        if (!MakeTex(family, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, victim->tex) ||
            !Srv(victim->tex.get(), PlainOf(family), victim->outSrv) || !Rtv(bb, rtvFmt, victim->rtv)) {
            *victim = OutSlot{};
            return nullptr;
        }
        if (bd.Format == TypelessOf(bd.Format) && SrgbOf(bd.Format) != DXGI_FORMAT_UNKNOWN) Rtv(bb, SrgbOf(bd.Format), victim->srgbRtv);
        Rtv(victim->tex.get(), PlainOf(family), victim->slotRtv);
        if (victim->srgbRtv) Rtv(victim->tex.get(), SrgbOf(family), victim->slotSrgbRtv);
        if ((bd.BindFlags & D3D11_BIND_SHADER_RESOURCE) && bd.Format != SrgbOf(bd.Format)) Srv(bb, PlainOf(family), victim->bbSrv);
        return victim;
    }

    void PollReuse(ID3D11DeviceContext* ctx) {
        for (auto& q : qReuse) {
            if (!q.pending) continue;
            UINT64 n = 0;
            if (ctx->GetData(q.q.get(), &n, sizeof n, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK) {
                q.pending = false;
                (n ? framesRecomputed : framesReused)++;
            }
        }
    }

    void PollSparse(ID3D11DeviceContext* ctx, Stats& st) {
        for (auto& g : cntStage) {
            if (!g.pending) continue;
            D3D11_MAPPED_SUBRESOURCE m;
            if (ctx->Map(g.buf.get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m) != S_OK) continue;
            const UINT n = *(const UINT*)m.pData;
            ctx->Unmap(g.buf.get(), 0);
            g.pending = false;
            countDone++;
            st.violations = (st.violations == (UINT64)-1 ? 0 : st.violations) + n;
            if (n) {
                for (auto& o : outs) { o.accAll = true; o.acc.clear(); }
                ctValid = false;
                violationsTotal += n;
            }
        }
    }

    void PollViolations(ID3D11DeviceContext* ctx, Stats& st) {
        for (auto& q : qCount) {
            if (!q.pending) continue;
            UINT64 n = 0;
            if (ctx->GetData(q.q.get(), &n, sizeof n, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK) {
                q.pending = false;
                countDone++;
                st.violations = (st.violations == (UINT64)-1 ? 0 : st.violations) + n;
                if (n) {
                    for (auto& o : outs) { o.accAll = true; o.acc.clear(); }
                    ctValid = false;
                    violationsTotal += n;
                }
            }
        }
    }

    RECT Clip(RECT r) const {
        r.left = std::max(0L, std::min((LONG)W, r.left));
        r.right = std::max(0L, std::min((LONG)W, r.right));
        r.top = std::max(0L, std::min((LONG)H, r.top));
        r.bottom = std::max(0L, std::min((LONG)H, r.bottom));
        return r;
    }
    void AddRects(std::vector<RECT>& acc, bool& all, const RECT* d, UINT n, bool everything) const {
        if (all) return;
        if (everything) { all = true; acc.clear(); return; }
        for (UINT i = 0; i < n; i++) {
            RECT r = Clip(d[i]);
            if (r.right > r.left && r.bottom > r.top) acc.push_back(r);
        }
        if (acc.size() > 4 * kMaxRects) { RECT u = BoundR(acc); acc.assign(1, u); }
    }
    static RECT BoundR(const std::vector<RECT>& v) {
        RECT u{LONG_MAX, LONG_MAX, LONG_MIN, LONG_MIN};
        for (auto& r : v) { u.left = std::min(u.left, r.left); u.top = std::min(u.top, r.top); u.right = std::max(u.right, r.right); u.bottom = std::max(u.bottom, r.bottom); }
        return u;
    }
    static D3D11_RECT Bound(const std::vector<D3D11_RECT>& v) { return BoundR(v); }
    void Grow(const std::vector<RECT>& in, int m, std::vector<D3D11_RECT>& out) const {
        out.clear();
        for (RECT r : in) {
            r.left -= m; r.top -= m; r.right += m; r.bottom += m;
            r = Clip(r);
            if (r.right <= r.left || r.bottom <= r.top) continue;
            bool merged = false;
            for (auto& o : out) {
                if (r.left <= o.right && o.left <= r.right && r.top <= o.bottom && o.top <= r.bottom) {
                    o.left = std::min(o.left, r.left); o.top = std::min(o.top, r.top);
                    o.right = std::max(o.right, r.right); o.bottom = std::max(o.bottom, r.bottom);
                    merged = true;
                    break;
                }
            }
            if (!merged) out.push_back(r);
        }
    }
    static void Upload(ID3D11DeviceContext* ctx, ID3D11Buffer* b, const void* data, size_t n) {
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ctx->Map(b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { memcpy(m.pData, data, n); ctx->Unmap(b, 0); }
    }
};

}
