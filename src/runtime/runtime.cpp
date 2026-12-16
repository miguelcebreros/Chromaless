#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <stdio.h>

#include "../shared/control.h"
#include "../engine/inplace.h"
#include "engine_settings.h"
#include "offsets.h"
#include "MinHook.h"

struct DirtyRects { RECT* first; RECT* last; };
typedef long(*Present_t)(void* self, void* dwmSwapChain, uint32_t arg2, DirtyRects* dirty, uint32_t arg4, bool* arg5, bool arg6);

static Present_t g_origPresent = nullptr;
static void*     g_presentTarget = nullptr;
extern "C" {
void* g_oeOrig = nullptr;
volatile uint32_t g_oeForce = 0;
volatile uint64_t g_oeQueries = 0;
volatile uint64_t g_oeForcedOff = 0;
volatile uint32_t g_oeInflight = 0;
void OverlaysEnabled_stub();
}
static void* g_oeTarget = nullptr;

static volatile LONG g_presentInflight = 0;

static chr::Offsets g_off;
static HANDLE       g_mapping = nullptr;
static ChrControl*  g_ctl = nullptr;
static HMODULE      g_self = nullptr;
static SIZE_T       g_selfSize = 0;
static HANDLE       g_mutex = nullptr;
static HMODULE      g_d3dcompiler = nullptr;
static pD3DCompile  g_compile = nullptr;
static bool         g_mhInit = false;

static CRITICAL_SECTION g_lock;
static volatile LONG g_tearing = 0;
static volatile LONG g_hookIntact = 1;
static uint8_t g_presentBytes[8], g_oeBytes[8];
static bool g_oeHooked = false;

static inplace::Corrector g_corr;
static ID3D11Device* g_dev = nullptr;
static bool          g_corrReady = false;
static UINT          g_lastW = 0, g_lastH = 0;
static DXGI_FORMAT   g_lastFmt = DXGI_FORMAT_UNKNOWN;

struct GpuTimer {
    static const int N = 8;
    struct Slot { ID3D11Query *dj = nullptr, *t0 = nullptr, *t1 = nullptr; bool pending = false; };
    Slot s[N];
    int next = 0;
    ID3D11Device* dev = nullptr;
    void Release() {
        for (auto& q : s) { if (q.dj) q.dj->Release(); if (q.t0) q.t0->Release(); if (q.t1) q.t1->Release(); q = Slot{}; }
        dev = nullptr;
    }
    bool Ensure(ID3D11Device* d) {
        if (d == dev) return true;
        Release();
        D3D11_QUERY_DESC a{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, b{D3D11_QUERY_TIMESTAMP, 0};
        for (auto& q : s)
            if (FAILED(d->CreateQuery(&a, &q.dj)) || FAILED(d->CreateQuery(&b, &q.t0)) || FAILED(d->CreateQuery(&b, &q.t1))) {
                Release();
                return false;
            }
        dev = d;
        return true;
    }
    void Poll(ID3D11DeviceContext* ctx, ChrStatus& st) {
        for (auto& q : s) {
            if (!q.pending) continue;
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj; UINT64 a = 0, b = 0;
            if (ctx->GetData(q.dj, &dj, sizeof dj, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
            if (ctx->GetData(q.t0, &a, sizeof a, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
            if (ctx->GetData(q.t1, &b, sizeof b, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
            q.pending = false;
            if (dj.Disjoint || dj.Frequency == 0 || b < a) continue;
            const uint64_t ns = (uint64_t)((double)(b - a) * 1e9 / (double)dj.Frequency);
            st.gpuNsTotal += ns;
            st.gpuSamples++;
            st.gpuUsLast = (uint32_t)(ns / 1000);
        }
    }
    Slot* Begin(ID3D11DeviceContext* ctx) {
        Slot& q = s[next];
        if (!dev || q.pending) return nullptr;
        next = (next + 1) % N;
        ctx->Begin(q.dj);
        ctx->End(q.t0);
        return &q;
    }
    void End(ID3D11DeviceContext* ctx, Slot* q) {
        if (!q) return;
        ctx->End(q->t1);
        ctx->End(q->dj);
        q->pending = true;
    }
};
static GpuTimer g_gpuTimer;

static void CopyMsg(char* dst, size_t n, const char* m) {
    size_t k = 0;
    for (; m && m[k] && k + 1 < n; k++) dst[k] = m[k];
    dst[k] = 0;
}
static void SetMsg(const char* m) { if (g_ctl) CopyMsg(g_ctl->status.message, sizeof g_ctl->status.message, m); }
static void SetStage(uint32_t stage, const char* msg) {
    if (!g_ctl) return;
    g_ctl->status.initStage = stage;
    if (msg) SetMsg(msg);
}

static int32_t ReadCtCancel() {
    int32_t v = 1;
    for (int tries = 0; tries < 8; tries++) {
        uint32_t a = g_ctl->seq;
        if (a & 1) continue;
        v = g_ctl->settings.ctCancel;
        uint32_t b = g_ctl->seq;
        if (a == b) break;
    }
    return v;
}

static bool Readable(const void* p, SIZE_T n) {
    if (!p) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(p, &mbi, sizeof mbi)) return false;
    if (mbi.State != MEM_COMMIT) return false;
    const DWORD rd = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                     PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if (!(mbi.Protect & rd) || (mbi.Protect & PAGE_GUARD)) return false;
    SIZE_T avail = (SIZE_T)((const uint8_t*)mbi.BaseAddress + mbi.RegionSize - (const uint8_t*)p);
    return avail >= n;
}

static bool ModuleOf(const void* addr, uint64_t* base) {
    *base = 0;
    HMODULE h = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)addr, &h))
        return false;
    *base = (uint64_t)h;
    return true;
}

typedef void* (*ThisRetPtr_t)(void* self);

struct BbAcq {
    uint64_t buffer = 0, primaryVtable = 0, texPtr = 0;
    uint32_t bufIsDDisplayBuffer = 0;
    const char* skip = nullptr;
    ID3D11Texture2D* tex = nullptr;
};

static void AcquireBackBuffer(void* dwmSwapChain, BbAcq& a) {
    auto fail = [&](const char* m) { a.skip = m; };
    if (!g_off.base || !g_off.verified) { fail("offsets not verified"); return; }
    if (!Readable(dwmSwapChain, sizeof(void*))) { fail("RDX (dwmSwapChain) not readable"); return; }

    void* scVt = nullptr;
    __try { scVt = *(void**)dwmSwapChain; } __except (EXCEPTION_EXECUTE_HANDLER) { fail("reading RDX vtable faulted"); return; }
    const uint64_t ddVt    = (uint64_t)(g_off.base + g_off.rvaDDisplaySwapChainVt);
    const uint64_t ddBufVt = (uint64_t)(g_off.base + g_off.rvaDDisplaySwapChainBufferVt);
    if ((uint64_t)scVt != ddVt) { fail("RDX vtable != CDDisplaySwapChain (no calls made)"); return; }

    if (g_off.slotGetBackBuffer <= 0) { fail("SlotGetBackBuffer not set"); return; }
    void* gbbFn = nullptr;
    __try { gbbFn = ((void**)scVt)[g_off.slotGetBackBuffer]; } __except (EXCEPTION_EXECUTE_HANDLER) { fail("reading GetBackBuffer slot faulted"); return; }
    { uint64_t mb = 0;
      if (!Readable(gbbFn, 1) || !ModuleOf(gbbFn, &mb)) { fail("GetBackBuffer slot not in a loaded module"); return; } }
    void* buf = nullptr;
    __try { buf = ((ThisRetPtr_t)gbbFn)(dwmSwapChain); } __except (EXCEPTION_EXECUTE_HANDLER) { fail("GetBackBuffer(this) call faulted"); return; }
    a.buffer = (uint64_t)buf;
    if (!buf || !Readable(buf, sizeof(void*))) { fail("GetBackBuffer returned null/unreadable"); return; }

    void* bufVt = nullptr;
    __try { bufVt = *(void**)buf; } __except (EXCEPTION_EXECUTE_HANDLER) { fail("reading buffer vtable faulted"); return; }
    a.bufIsDDisplayBuffer = ((uint64_t)bufVt == ddBufVt) ? 1 : 0;
    { void* primVt = nullptr;
      if (Readable((uint8_t*)buf - 0x10, sizeof(void*))) {
          __try { primVt = *(void**)((uint8_t*)buf - 0x10); } __except (EXCEPTION_EXECUTE_HANDLER) { primVt = nullptr; }
          a.primaryVtable = (uint64_t)primVt; } }

    void* texRaw = nullptr;
    if (a.bufIsDDisplayBuffer) {
        if (g_off.slotGetD3D11Resource <= 0) { fail("SlotGetD3D11Resource not set"); return; }
        void* getResFn = nullptr;
        __try { getResFn = ((void**)bufVt)[g_off.slotGetD3D11Resource]; } __except (EXCEPTION_EXECUTE_HANDLER) { fail("reading GetD3D11Resource slot faulted"); return; }
        { uint64_t mb = 0;
          if (!Readable(getResFn, 1) || !ModuleOf(getResFn, &mb)) { fail("GetD3D11Resource slot not in a loaded module"); return; } }
        __try { texRaw = ((ThisRetPtr_t)getResFn)(buf); } __except (EXCEPTION_EXECUTE_HANDLER) { fail("GetD3D11Resource(this) call faulted"); return; }
    } else {
        if (!g_off.rvaGetTexture2D) { fail("offsets have no GetTexture2D RVA"); return; }
        if (!a.primaryVtable) { fail("primary vtable (buffer-0x10) unreadable"); return; }
        void* realFn = (void*)(g_off.base + g_off.rvaGetTexture2D);
        void** pvt = (void**)a.primaryVtable;
        void* slotFn = nullptr;
        for (int i = 0; i < 48; i++) {
            void* fn = nullptr;
            __try { fn = pvt[i]; } __except (EXCEPTION_EXECUTE_HANDLER) { break; }
            if (!Readable(fn, 12)) continue;
            const uint8_t* b = (const uint8_t*)fn;
            void* target = fn;
            if (b[0] == 0x48 && b[1] == 0x81 && b[2] == 0xE9 && b[7] == 0xE9) target = (void*)(b + 12 + *(const int32_t*)(b + 8));
            else if (b[0] == 0xE9)                                           target = (void*)(b + 5  + *(const int32_t*)(b + 1));
            if (fn == realFn || target == realFn) { slotFn = fn; break; }
        }
        if (!slotFn) { fail("GetTexture2D not found in the primary vtable (direct or 1-level thunk)"); return; }
        void* self2 = (uint8_t*)buf - 0x10;
        texRaw = (void*)~0ull;
        __try { texRaw = ((ThisRetPtr_t)slotFn)(self2); } __except (EXCEPTION_EXECUTE_HANDLER) { texRaw = (void*)~0ull; }
        if (texRaw == (void*)~0ull) { fail("GetTexture2D(this) call faulted"); return; }
        a.texPtr = (uint64_t)texRaw;
    }

    if (!texRaw || !Readable(texRaw, sizeof(void*))) { fail("back-buffer resource is null/unreadable"); return; }
    ID3D11Texture2D* tex = nullptr;
    __try {
        if (FAILED(((IUnknown*)texRaw)->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex))) tex = nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { tex = nullptr; }
    if (!tex) { fail("back-buffer resource is not a QI-able ID3D11Texture2D"); return; }
    a.tex = tex;
    a.skip = nullptr;
}

static bool EnsureEngine(ID3D11Device* dev, const D3D11_TEXTURE2D_DESC& bd) {
    if (dev != g_dev) {
        g_corr.Release();
        g_corrReady = false;
        if (g_dev) { g_dev->Release(); g_dev = nullptr; }
        g_dev = dev; g_dev->AddRef();
        if (!g_corr.Init(g_dev, g_compile)) { SetMsg("Corrector::Init failed"); return false; }
        g_corrReady = true;
        g_lastW = g_lastH = 0; g_lastFmt = DXGI_FORMAT_UNKNOWN;
    }
    if (!g_corrReady) return false;
    if (bd.Width != g_lastW || bd.Height != g_lastH || bd.Format != g_lastFmt) {
        g_corr.Reset();
        g_lastW = bd.Width; g_lastH = bd.Height; g_lastFmt = bd.Format;
    }
    return true;
}

static void UpdateCompositionForce() {
    ChrControl* c = g_ctl;
    if (!c) return;
    const bool on = c->forceComposition && !c->compSuspended && c->active && !c->observeOnly && !c->unloadRequest &&
                    c->status.compHook && !InterlockedCompareExchange(&g_tearing, 0, 0) && g_hookIntact;
    g_oeForce = on ? 1u : 0u;
    c->status.overlaysQueries = g_oeQueries;
    c->status.overlaysForcedOff = g_oeForcedOff;
}

static void OnPresent(void* dwmSwapChain, DirtyRects* dirty) {
    if (!g_ctl) return;
    UpdateCompositionForce();
    g_ctl->heartbeat++;
    g_ctl->status.presentsSeen++;

    if (InterlockedCompareExchange(&g_tearing, 0, 0) || !g_hookIntact || g_ctl->unloadRequest) {
        g_ctl->status.lastSkipReason = CHR_SKIP_UNLOADING;
        return;
    }
    if (!g_ctl->active) { g_ctl->status.lastSkipReason = CHR_SKIP_INACTIVE; return; }

    if (!TryEnterCriticalSection(&g_lock)) return;
    __try {
        if (InterlockedCompareExchange(&g_tearing, 0, 0)) __leave;

        BbAcq acq;
        AcquireBackBuffer(dwmSwapChain, acq);
        if (!acq.tex) {
            g_ctl->status.lastSkipReason = CHR_SKIP_NO_BACKBUFFER;
            if (acq.skip) SetMsg(acq.skip);
            __leave;
        }
        ID3D11Texture2D* bb = acq.tex;

        D3D11_TEXTURE2D_DESC bd; bb->GetDesc(&bd);
        g_ctl->status.bbWidth = bd.Width; g_ctl->status.bbHeight = bd.Height; g_ctl->status.bbFormat = bd.Format;
        g_ctl->status.bbMisc = bd.MiscFlags;
        g_ctl->status.bbBind = bd.BindFlags;

        const UINT kProtected = D3D11_RESOURCE_MISC_HW_PROTECTED | D3D11_RESOURCE_MISC_RESTRICTED_CONTENT |
                                D3D11_RESOURCE_MISC_RESTRICT_SHARED_RESOURCE | D3D11_RESOURCE_MISC_RESTRICT_SHARED_RESOURCE_DRIVER;
        if (bd.MiscFlags & kProtected) {
            g_ctl->status.protectedPresents++;
            if (g_ctl->forceComposition && !g_ctl->compSuspended) {
                g_ctl->compSuspended = 1;
                UpdateCompositionForce();
            }
            g_ctl->status.ran = 0;
            g_ctl->status.lastSkipReason = CHR_SKIP_HW_PROTECTED;
            SetMsg("protected (DRM) back buffer: present passed through untouched");
            if (g_corrReady) g_corr.Reset();
            bb->Release();
            __leave;
        }

        ID3D11Device* dev = nullptr; bb->GetDevice(&dev);
        ID3D11DeviceContext* ctx = nullptr; if (dev) dev->GetImmediateContext(&ctx);
        if (!dev || !ctx) { if (ctx) ctx->Release(); if (dev) dev->Release(); bb->Release();
                            g_ctl->status.lastSkipReason = CHR_SKIP_ENGINE; SetMsg("no device/context from the back buffer"); __leave; }

        const inplace::Settings s = chr::MakeEngineSettings(ReadCtCancel());

        if (g_ctl->observeOnly) {
            g_ctl->status.ran = 0; g_ctl->status.lastSkipReason = CHR_OK;
            ctx->Release(); dev->Release(); bb->Release(); __leave;
        }

        if (!EnsureEngine(dev, bd)) { ctx->Release(); dev->Release(); bb->Release();
                                      g_ctl->status.lastSkipReason = CHR_SKIP_ENGINE; __leave; }

        g_corr.fullWrite = (g_ctl->forcePartial == 0);
        g_corr.checkRects = (g_ctl->checkRects != 0);
        g_corr.reuseUnchanged = (g_ctl->reuseUnchanged != 0);
        g_corr.sparseTiles = (g_ctl->sparseTiles != 0);

        UINT n = 0; const RECT* d = nullptr;
        if (dirty && dirty->last > dirty->first) { d = dirty->first; n = (UINT)(dirty->last - dirty->first); }
        bool allDirty = (d == nullptr || n == 0);
        if (g_corr.fullWrite) allDirty = true;

        g_gpuTimer.Ensure(dev);
        g_gpuTimer.Poll(ctx, g_ctl->status);
        GpuTimer::Slot* gts = g_gpuTimer.Begin(ctx);
        inplace::Stats r = g_corr.Process(ctx, bb, d, n, allDirty, s);
        g_gpuTimer.End(ctx, gts);

        g_ctl->status.ran = r.ran ? 1 : 0;
        g_ctl->status.fullWrite = r.fullWrite ? 1 : 0;
        g_ctl->status.rects = r.rects;
        g_ctl->status.writeRects = r.writeRects;
        g_ctl->status.violations = r.violations;
        if (r.ran) g_ctl->status.presentsCorrected++;
        g_ctl->status.framesReused = g_corr.FramesReused();
        g_ctl->status.framesRecomputed = g_corr.FramesRecomputed();
        g_ctl->status.framesSparse = g_corr.FramesSparse();
        g_ctl->status.lastSkipReason = r.skipped ? CHR_SKIP_ENGINE : CHR_OK;
        if (r.skipped) SetMsg(r.skipped);

        ctx->Release(); dev->Release(); bb->Release();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_ctl->status.lastSkipReason = CHR_SKIP_ENGINE;
        SetMsg("exception in OnPresent (passed through)");
    }
    LeaveCriticalSection(&g_lock);
}

static long Present_hook(void* self, void* dwmSwapChain, uint32_t arg2, DirtyRects* dirty, uint32_t arg4, bool* arg5, bool arg6) {
    InterlockedIncrement(&g_presentInflight);
    OnPresent(dwmSwapChain, dirty);
    const long r = g_origPresent(self, dwmSwapChain, arg2, dirty, arg4, arg5, arg6);
    if (InterlockedDecrement(&g_presentInflight) == 0) WakeByAddressAll((PVOID)&g_presentInflight);
    return r;
}

static void SetCompMsg(const char* m) { CopyMsg(g_ctl->status.compMessage, sizeof g_ctl->status.compMessage, m); }

static void InstallCompositionHook() {
    g_ctl->status.compHook = 0;
    if (!g_off.oePrologueLen) { SetCompMsg("unavailable: offsets have no OverlaysEnabledPrologue"); return; }
    if (!g_off.oeVerified)    { SetCompMsg("unavailable: OverlaysEnabled bytes differ from the offsets"); return; }
    void* t = g_off.fn(g_off.rvaOverlaysEnabled);
    if (MH_CreateHook(t, (void*)&OverlaysEnabled_stub, &g_oeOrig) != MH_OK) { SetCompMsg("unavailable: MH_CreateHook failed"); return; }
    if (MH_EnableHook(t) != MH_OK) { MH_RemoveHook(t); g_oeOrig = nullptr; SetCompMsg("unavailable: MH_EnableHook failed"); return; }
    g_oeTarget = t;
    memcpy(g_oeBytes, t, sizeof g_oeBytes);
    g_oeHooked = true;
    g_ctl->status.compHook = 1;
    SetCompMsg("installed");
}

static bool OpenControl() {
    g_mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, kChrMappingName);
    if (!g_mapping) return false;
    g_ctl = (ChrControl*)MapViewOfFile(g_mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(ChrControl));
    if (!g_ctl) { CloseHandle(g_mapping); g_mapping = nullptr; return false; }
    if (g_ctl->magic != CHR_CONTROL_MAGIC || g_ctl->version != CHR_CONTROL_VERSION || g_ctl->size != sizeof(ChrControl)) {
        UnmapViewOfFile(g_ctl); g_ctl = nullptr; CloseHandle(g_mapping); g_mapping = nullptr;
        return false;
    }
    SetStage(CHR_INIT_CONTROL_OPEN, nullptr);
    return true;
}

static bool Install() {
    g_mutex = CreateMutexW(nullptr, FALSE, kChrRuntimeMutex);
    if (!g_mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        SetStage(CHR_INIT_FAILED, "another Chromaless runtime is already loaded in DWM (restart Windows to clear it)");
        return false;
    }
    const wchar_t* path = g_ctl->offsetsPath;
    bool term = false;
    for (size_t i = 0; i < CHR_MAX_PATH; i++) { if (path[i] == L'\0') { term = true; break; } }
    if (!term || path[0] == L'\0') { SetStage(CHR_INIT_FAILED, "offsets path from Chromaless.exe is empty"); return false; }

    char err[256];
    if (!chr::Loader::LoadIni(path, g_off, err, sizeof err)) { SetStage(CHR_INIT_FAILED, err); return false; }
    SetStage(CHR_INIT_OFFSETS_LOADED, nullptr);
    if (!chr::Loader::VerifyLoaded(g_off, err, sizeof err)) { SetStage(CHR_INIT_FAILED, err); return false; }
    g_ctl->status.dwmcoreVerified = 1;
    g_ctl->status.dwmcoreTimeDateStamp = g_off.timeDateStamp;
    g_ctl->status.dwmcoreSizeOfImage = g_off.sizeOfImage;
    SetStage(CHR_INIT_VERIFIED, nullptr);

    g_d3dcompiler = LoadLibraryW(L"d3dcompiler_47.dll");
    if (!g_d3dcompiler) { SetStage(CHR_INIT_FAILED, "d3dcompiler_47.dll not found"); return false; }
    g_compile = (pD3DCompile)GetProcAddress(g_d3dcompiler, "D3DCompile");
    if (!g_compile) { SetStage(CHR_INIT_FAILED, "D3DCompile not found"); return false; }

    if (MH_Initialize() != MH_OK) { SetStage(CHR_INIT_FAILED, "MH_Initialize failed"); return false; }
    g_mhInit = true;
    SetStage(CHR_INIT_MH_INIT, nullptr);
    void* target = g_off.fn(g_off.rvaPresent);
    if (MH_CreateHook(target, (void*)&Present_hook, (void**)&g_origPresent) != MH_OK) { SetStage(CHR_INIT_FAILED, "MH_CreateHook failed"); return false; }
    SetStage(CHR_INIT_MH_CREATED, nullptr);
    if (MH_EnableHook(target) != MH_OK) { SetStage(CHR_INIT_FAILED, "MH_EnableHook failed"); return false; }
    g_presentTarget = target;
    memcpy(g_presentBytes, target, sizeof g_presentBytes);
    g_ctl->status.hooked = 1;
    g_ctl->status.hookIntact = 1;
    InstallCompositionHook();
    SetStage(CHR_INIT_HOOKED, "hook installed");
    return true;
}

static bool HooksIntact() {
    if (g_presentTarget && memcmp(g_presentTarget, g_presentBytes, sizeof g_presentBytes) != 0) return false;
    if (g_oeHooked && memcmp(g_oeTarget, g_oeBytes, sizeof g_oeBytes) != 0) return false;
    return true;
}

static bool InRange(DWORD64 ip, const void* base, SIZE_T len) {
    return base && ip >= (DWORD64)base && ip < (DWORD64)base + len;
}

static bool NoThreadInside() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    const DWORD pid = GetCurrentProcessId(), me = GetCurrentThreadId();
    bool clean = true;
    THREADENTRY32 te{sizeof te};
    for (BOOL ok = Thread32First(snap, &te); ok && clean; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == me) continue;
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, te.th32ThreadID);
        if (!h) continue;
        if (SuspendThread(h) != (DWORD)-1) {
            CONTEXT c{};
            c.ContextFlags = CONTEXT_CONTROL;
            if (!GetThreadContext(h, &c)) clean = false;
            else if (InRange(c.Rip, g_self, g_selfSize) || InRange(c.Rip, (void*)g_origPresent, 64) ||
                     InRange(c.Rip, g_oeOrig, 64))
                clean = false;
            ResumeThread(h);
        }
        CloseHandle(h);
    }
    CloseHandle(snap);
    return clean;
}

static void ReleaseEngine() {
    EnterCriticalSection(&g_lock);
    g_corr.Release();
    g_gpuTimer.Release();
    g_corrReady = false;
    if (g_dev) { g_dev->Release(); g_dev = nullptr; }
    LeaveCriticalSection(&g_lock);
}

static bool Drain() {
    InterlockedExchange(&g_tearing, 1);
    g_oeForce = 0;
    if (g_ctl) { g_ctl->status.unloadState = CHR_UNLOAD_DRAINING; UpdateCompositionForce(); }
    if (!g_mhInit) { ReleaseEngine(); return true; }
    if (!g_hookIntact || !HooksIntact()) {
        g_hookIntact = 0;
        ReleaseEngine();
        return false;
    }
    if (MH_DisableHook(MH_ALL_HOOKS) != MH_OK) { ReleaseEngine(); return false; }
    if (g_ctl) g_ctl->status.hooked = 0;

    const ULONGLONG deadline = GetTickCount64() + 5000;
    for (;;) {
        LONG v;
        while ((v = g_presentInflight) != 0) {
            const ULONGLONG now = GetTickCount64();
            if (now >= deadline) { ReleaseEngine(); return false; }
            WaitOnAddress(&g_presentInflight, &v, sizeof v, (DWORD)(deadline - now));
        }
        while (g_oeInflight != 0) {
            if (GetTickCount64() >= deadline) { ReleaseEngine(); return false; }
            SwitchToThread();
        }
        if (g_presentInflight == 0 && g_oeInflight == 0 && NoThreadInside()) break;
        if (GetTickCount64() >= deadline) { ReleaseEngine(); return false; }
        SwitchToThread();
    }
    MH_Uninitialize();
    g_mhInit = false;
    g_origPresent = nullptr; g_oeOrig = nullptr;
    ReleaseEngine();
    return true;
}

static void CloseControl() {
    if (g_ctl && g_ctl->hostProcess) CloseHandle((HANDLE)(uintptr_t)g_ctl->hostProcess);
    if (g_ctl) { UnmapViewOfFile(g_ctl); g_ctl = nullptr; }
    if (g_mapping) { CloseHandle(g_mapping); g_mapping = nullptr; }
}

static DWORD WINAPI ControlThread(LPVOID) {
    {
        auto* dos = (IMAGE_DOS_HEADER*)g_self;
        auto* nt = (IMAGE_NT_HEADERS*)((uint8_t*)g_self + dos->e_lfanew);
        g_selfSize = nt->OptionalHeader.SizeOfImage;
    }
    if (!OpenControl()) FreeLibraryAndExitThread(g_self, 0);
    InitializeCriticalSection(&g_lock);

    const bool installed = Install();
    HANDLE host = g_ctl->hostProcess ? (HANDLE)(uintptr_t)g_ctl->hostProcess : nullptr;
    HANDLE tick = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    if (installed) {
        for (;;) {
            const DWORD w = WaitForSingleObject(host ? host : tick, 100);
            g_ctl->status.controlTick++;
            if (g_hookIntact && !HooksIntact()) {
                g_hookIntact = 0;
                g_ctl->status.hookIntact = 0;
                SetMsg("the DWM hook was overwritten by other software: correction stopped");
            }
            UpdateCompositionForce();
            if (g_ctl->unloadRequest) break;
            if (host && w == WAIT_OBJECT_0) break;
        }
    }
    if (tick) CloseHandle(tick);

    const bool freeable = Drain();
    if (!freeable) {
        g_ctl->status.unloadState = CHR_UNLOAD_STUCK;
        SetMsg(g_hookIntact ? "DWM was busy: the runtime is inert and stays loaded until DWM restarts"
                            : "another program patched the same DWM function: the runtime is inert and stays loaded until DWM restarts");
        CloseControl();
        return 0;
    }
    g_ctl->status.unloadState = CHR_UNLOAD_DONE;
    CloseControl();
    if (g_d3dcompiler) { FreeLibrary(g_d3dcompiler); g_d3dcompiler = nullptr; }
    if (g_mutex) { CloseHandle(g_mutex); g_mutex = nullptr; }
    DeleteCriticalSection(&g_lock);
    FreeLibraryAndExitThread(g_self, 0);
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = h;
        DisableThreadLibraryCalls(h);
        HANDLE t = CreateThread(nullptr, 0, ControlThread, nullptr, 0, nullptr);
        if (!t) return FALSE;
        CloseHandle(t);
    }
    return TRUE;
}
