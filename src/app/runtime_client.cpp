#include "runtime_client.h"

#include <sddl.h>

namespace chr {

namespace {

struct Exclusive {
    SRWLOCK& l;
    explicit Exclusive(SRWLOCK& x) : l(x) { AcquireSRWLockExclusive(&l); }
    ~Exclusive() { ReleaseSRWLockExclusive(&l); }
};
struct Shared {
    SRWLOCK& l;
    explicit Shared(SRWLOCK& x) : l(x) { AcquireSRWLockShared(&l); }
    ~Shared() { ReleaseSRWLockShared(&l); }
};

std::wstring Widen(const char* s, size_t cap) {
    size_t n = 0;
    while (n < cap && s[n]) n++;
    std::wstring w;
    for (size_t i = 0; i < n; i++) w += (wchar_t)(unsigned char)s[i];
    return w;
}

}

const wchar_t* RtStateName(RtState s) {
    switch (s) {
        case RtState::Stopped: return L"Not loaded";
        case RtState::Starting: return L"Starting";
        case RtState::Running: return L"Running";
        case RtState::Stopping: return L"Stopping";
        case RtState::Failed: return L"Failed";
        case RtState::HookLost: return L"Hook lost";
        case RtState::TargetExited: return L"DWM restarted";
        case RtState::Stuck: return L"Inert (still loaded)";
        case RtState::Unresponsive: return L"Not responding";
    }
    return L"?";
}

RuntimeClient::RuntimeClient(const RtConfig& cfg) : cfg_(cfg) {}

RuntimeClient::~RuntimeClient() {
    Exclusive x(lock_);
    DestroyBlock();
}

void RuntimeClient::SetState(RtState s, const std::wstring& err) {
    Exclusive x(lock_);
    state_ = s;
    error_ = err;
}

RtState RuntimeClient::State() const {
    Shared s(lock_);
    return state_;
}

bool RuntimeClient::CreateBlock(const std::wstring& readerSid, std::wstring& err) {
    std::wstring sddl = L"O:BAG:BAD:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x6;;;" + readerSid + L")S:(ML;;NW;;;HI)";
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr)) {
        err = WinErr(L"build the control block ACL", GetLastError());
        return false;
    }
    SECURITY_ATTRIBUTES sa{sizeof sa, sd, FALSE};
    HANDLE m = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(ChrControl), kChrMappingName);
    const DWORD e = GetLastError();
    LocalFree(sd);
    if (!m) { err = WinErr(L"create the control block", e); return false; }
    if (e == ERROR_ALREADY_EXISTS) {
        CloseHandle(m);
        err = L"the control block already exists: another Chromaless instance, or a runtime from an earlier session, "
              L"is still attached";
        return false;
    }
    auto* c = (ChrControl*)MapViewOfFile(m, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(ChrControl));
    if (!c) { err = WinErr(L"map the control block", GetLastError()); CloseHandle(m); return false; }
    memset(c, 0, sizeof *c);
    c->magic = CHR_CONTROL_MAGIC;
    c->version = CHR_CONTROL_VERSION;
    c->size = sizeof(ChrControl);
    c->active = 0;
    c->seq = 2;
    Exclusive x(lock_);
    mapping_ = m;
    ctl_ = c;
    return true;
}

void RuntimeClient::DestroyBlock() {
    if (ctl_) UnmapViewOfFile(ctl_);
    if (mapping_) CloseHandle(mapping_);
    ctl_ = nullptr;
    mapping_ = nullptr;
}

void RuntimeClient::WriteFlagsLocked(const RtFlags& f) {
    ChrControl* c = ctl_;
    c->observeOnly = f.observeOnly ? 1 : 0;
    c->forcePartial = f.forcePartial ? 1 : 0;
    c->checkRects = f.checkRects ? 1 : 0;
    c->reuseUnchanged = f.reuseUnchanged ? 1 : 0;
    c->sparseTiles = f.sparseTiles ? 1 : 0;
    if (f.forceComposition && !c->forceComposition) c->compSuspended = 0;
    c->forceComposition = f.forceComposition ? 1 : 0;
    const int32_t ct = f.ctCancel ? 1 : 0;
    if (c->settings.ctCancel != ct) {
        c->seq = c->seq + 1;
        MemoryBarrier();
        c->settings.ctCancel = ct;
        MemoryBarrier();
        c->seq = c->seq + 1;
    }
    MemoryBarrier();
    c->active = f.active ? 1 : 0;
}

void RuntimeClient::ApplyFlags(const RtFlags& f) {
    Exclusive x(lock_);
    if (!ctl_ || ctl_->unloadRequest) return;
    if (state_ == RtState::HookLost || state_ == RtState::Stuck) return;
    WriteFlagsLocked(f);
}

void RuntimeClient::PassThroughNow() {
    Exclusive x(lock_);
    if (ctl_) ctl_->active = 0;
}

void RuntimeClient::Rearm() {
    Exclusive x(lock_);
    if (ctl_) ctl_->compSuspended = 0;
}

RtSnapshot RuntimeClient::Snapshot() const {
    RtSnapshot s;
    Shared l(lock_);
    s.state = state_;
    s.error = error_;
    s.targetPid = target_.Pid();
    s.stagedDir = staged_.dir;
    s.dllSha256 = staged_.dllSha256;
    s.iniSha256 = staged_.iniSha256;
    s.correctedAtStart = correctedAtStart_;
    if (ctl_) {
        const ChrControl* c = ctl_;
        s.haveBlock = true;
        s.flags.active = c->active != 0;
        s.flags.observeOnly = c->observeOnly != 0;
        s.flags.forcePartial = c->forcePartial != 0;
        s.flags.checkRects = c->checkRects != 0;
        s.flags.reuseUnchanged = c->reuseUnchanged != 0;
        s.flags.sparseTiles = c->sparseTiles != 0;
        s.flags.forceComposition = c->forceComposition != 0;
        s.flags.ctCancel = c->settings.ctCancel != 0;
        s.compSuspended = c->compSuspended != 0;
        s.heartbeat = c->heartbeat;
        memcpy(&s.status, (const void*)&c->status, sizeof s.status);
    }
    return s;
}

bool RuntimeClient::WaitModuleGone(DWORD ms) {
    const ULONGLONG end = GetTickCount64() + ms;
    for (;;) {
        if (target_.Exited()) return true;
        ModuleInfo mi; std::wstring e;
        if (target_.FindModule(L"Chromaless.dll", mi, e) && !mi.present) return true;
        if (GetTickCount64() >= end) return false;
        Sleep(25);
    }
}

void RuntimeClient::FinishFailedLoad() {
    const ULONGLONG end = GetTickCount64() + cfg_.unloadTimeoutMs;
    while (ctl_ && ctl_->status.initStage != CHR_INIT_NONE && ctl_->status.unloadState != CHR_UNLOAD_DONE &&
           ctl_->status.unloadState != CHR_UNLOAD_STUCK && GetTickCount64() < end && !target_.Exited())
        Sleep(20);
    const bool neverOpened = ctl_ && ctl_->status.initStage == CHR_INIT_NONE;
    WaitModuleGone(cfg_.moduleGoneTimeoutMs);
    if (neverOpened) target_.CloseRemoteHandle(remoteHost_);
    remoteHost_ = 0;
    staged_.ReleaseLocks();
    Exclusive x(lock_);
    DestroyBlock();
}

bool RuntimeClient::Start(const RtFlags& flags, std::wstring& err) {
    {
        Exclusive x(lock_);
        if (ctl_) {
            err = L"a runtime from this session is still attached (state: " + std::wstring(RtStateName(state_)) +
                  L"); it must be stopped first";
            return false;
        }
        state_ = RtState::Starting;
        error_.clear();
    }
    auto fail = [&](const std::wstring& e) {
        err = e;
        staged_.ReleaseLocks();
        target_.Close();
        SetState(RtState::Failed, e);
        return false;
    };

    std::wstring e;
    if (cfg_.targetPidOverride ? !target_.OpenPid(cfg_.targetPidOverride, e) : !target_.OpenDwm(e)) return fail(e);
    std::wstring sid;
    if (!ProcessUserSid(target_.Handle(), sid, e)) return fail(e);
    ModuleInfo mi;
    if (!target_.FindModule(L"Chromaless.dll", mi, e)) return fail(e);
    if (mi.present)
        return fail(L"a Chromaless runtime is already loaded in DWM (left inert by an earlier session). Sign out and "
                    L"back in, or restart Windows, to clear it.");
    if (GetFileAttributesW(cfg_.sourceIni.c_str()) == INVALID_FILE_ATTRIBUTES)
        return fail(L"offsets file not found: " + cfg_.sourceIni + L" (generate it with tools\\dwm_symbols.py)");
    if (!target_.VerifyOffsetsAgainstTarget(cfg_.sourceIni.c_str(), e)) return fail(e);

    StageRequest req;
    req.sourceDll = cfg_.sourceDll;
    req.sourceIni = cfg_.sourceIni;
    req.expectedDllSha256 = cfg_.expectedDllSha256;
    req.readerSid = sid;
    req.rootOverride = cfg_.stagingOverride;
    if (!StageRuntime(req, staged_, e)) return fail(L"staging failed: " + e);
    if (!target_.VerifyOffsetsAgainstTarget(staged_.iniPath.c_str(), e)) return fail(e);

    if (!CreateBlock(sid, e)) return fail(e);
    remoteHost_ = target_.DuplicateSelfInto(e);
    if (!remoteHost_) { Exclusive x(lock_); DestroyBlock(); return fail(e); }
    {
        Exclusive x(lock_);
        ctl_->hostProcess = remoteHost_;
        wcsncpy_s(ctl_->offsetsPath, staged_.iniPath.c_str(), _TRUNCATE);
        RtFlags pre = flags;
        pre.active = false;
        WriteFlagsLocked(pre);
    }
    if (!target_.LoadLibraryRemote(staged_.dllPath, cfg_.loadTimeoutMs, e)) {
        std::wstring why = e;
        if (ctl_->status.initStage == CHR_INIT_FAILED)
            why = L"the runtime refused to start: " + Widen(ctl_->status.message, sizeof ctl_->status.message);
        FinishFailedLoad();
        return fail(why);
    }

    const ULONGLONG end = GetTickCount64() + cfg_.initTimeoutMs;
    for (;;) {
        const uint32_t st = ctl_->status.initStage;
        if (st == CHR_INIT_HOOKED || st == CHR_INIT_FAILED) break;
        if (target_.Exited()) {
            { Exclusive x(lock_); DestroyBlock(); }
            remoteHost_ = 0;
            staged_.ReleaseLocks();
            target_.Close();
            err = L"DWM exited while the runtime was starting";
            SetState(RtState::TargetExited, err);
            return false;
        }
        if (GetTickCount64() >= end) {
            ctl_->unloadRequest = 1;
            staged_.ReleaseLocks();
            err = L"the runtime did not finish initialising within " + std::to_wstring(cfg_.initTimeoutMs / 1000) +
                  L" s (stage " + std::to_wstring(st) + L"); an unload was requested";
            SetState(RtState::Unresponsive, err);
            return false;
        }
        Sleep(20);
    }
    if (ctl_->status.initStage == CHR_INIT_FAILED) {
        std::wstring why = L"the runtime refused to start: " + Widen(ctl_->status.message, sizeof ctl_->status.message);
        FinishFailedLoad();
        return fail(why);
    }
    if (!ctl_->status.hooked || !ctl_->status.dwmcoreVerified || !ctl_->status.hookIntact) {
        ctl_->unloadRequest = 1;
        std::wstring m;
        Stop(m);
        return fail(L"the runtime reported an inconsistent installed state; it was unloaded");
    }
    staged_.ReleaseLocks();

    {
        Exclusive x(lock_);
        WriteFlagsLocked(flags);
        lastTick_ = ctl_->status.controlTick;
        lastTickChange_ = GetTickCount64();
        correctedAtStart_ = ctl_->status.presentsCorrected;
        state_ = RtState::Running;
        error_.clear();
    }
    return true;
}

bool RuntimeClient::Stop(std::wstring& msg) {
    msg.clear();
    if (!ctl_) {
        const RtState s = State();
        if (s == RtState::Stuck) { msg = L"the runtime is inert and stays loaded in DWM until DWM restarts"; return false; }
        target_.Close();
        if (s != RtState::Failed && s != RtState::TargetExited) SetState(RtState::Stopped, L"");
        return true;
    }
    if (target_.Exited()) {
        { Exclusive x(lock_); DestroyBlock(); }
        target_.Close();
        SetState(RtState::TargetExited, L"DWM exited; the runtime went with it");
        return true;
    }
    {
        Exclusive x(lock_);
        ctl_->active = 0;
        MemoryBarrier();
        ctl_->unloadRequest = 1;
        state_ = RtState::Stopping;
    }
    const ULONGLONG end = GetTickCount64() + cfg_.unloadTimeoutMs;
    uint32_t us = 0;
    for (;;) {
        us = ctl_->status.unloadState;
        if (us == CHR_UNLOAD_DONE || us == CHR_UNLOAD_STUCK) break;
        if (target_.Exited()) break;
        if (GetTickCount64() >= end) {
            msg = L"the runtime did not confirm shutdown within " + std::to_wstring(cfg_.unloadTimeoutMs / 1000) +
                  L" s. Correction was switched to pass-through. If the desktop misbehaves, sign out and back in.";
            SetState(RtState::Unresponsive, msg);
            return false;
        }
        Sleep(20);
    }
    if (target_.Exited() && us != CHR_UNLOAD_STUCK) {
        { Exclusive x(lock_); DestroyBlock(); }
        target_.Close();
        SetState(RtState::TargetExited, L"DWM exited during shutdown; the runtime went with it");
        return true;
    }
    if (us == CHR_UNLOAD_STUCK) {
        msg = L"the runtime could not prove it was safe to unload and stays loaded, inert (no correction, hooks "
              L"disabled or left to the other program) until DWM restarts: " +
              Widen(ctl_->status.message, sizeof ctl_->status.message);
        { Exclusive x(lock_); DestroyBlock(); }
        SetState(RtState::Stuck, msg);
        return false;
    }
    if (!WaitModuleGone(cfg_.moduleGoneTimeoutMs)) {
        msg = L"the runtime reported shutdown, but its module is still loaded in DWM after " +
              std::to_wstring(cfg_.moduleGoneTimeoutMs / 1000) + L" s";
        SetState(RtState::Unresponsive, msg);
        return false;
    }
    { Exclusive x(lock_); DestroyBlock(); }
    remoteHost_ = 0;
    target_.Close();
    SetState(RtState::Stopped, L"");
    return true;
}

bool RuntimeClient::Poll() {
    const RtState s = State();
    if (!ctl_ || s == RtState::Starting || s == RtState::Stopping) return false;
    if (target_.Exited()) {
        { Exclusive x(lock_); DestroyBlock(); }
        target_.Close();
        remoteHost_ = 0;
        SetState(RtState::TargetExited, L"DWM exited or restarted, and the runtime went with it. Correction is off. "
                                        L"It is not reinstalled automatically: use Activate to start it again.");
        return true;
    }
    if (s == RtState::HookLost) return false;

    const ChrStatus& st = ctl_->status;
    if (!st.hookIntact && st.hooked) {
        PassThroughNow();
        SetState(RtState::HookLost, L"Another program overwrote the DWM hook. Correction was stopped and will not be "
                                    L"reinstalled automatically. " + Widen(st.message, sizeof st.message));
        return true;
    }
    if (st.unloadState == CHR_UNLOAD_STUCK) {
        std::wstring m = L"the runtime stopped itself and stays loaded, inert: " + Widen(st.message, sizeof st.message);
        { Exclusive x(lock_); DestroyBlock(); }
        SetState(RtState::Stuck, m);
        return true;
    }
    if (st.unloadState == CHR_UNLOAD_DONE || st.unloadState == CHR_UNLOAD_DRAINING) {
        if (st.unloadState == CHR_UNLOAD_DONE && WaitModuleGone(cfg_.moduleGoneTimeoutMs)) {
            const bool requested = ctl_->unloadRequest != 0;
            { Exclusive x(lock_); DestroyBlock(); }
            target_.Close();
            remoteHost_ = 0;
            if (requested) SetState(RtState::Stopped, L"");
            else SetState(RtState::Failed, L"the runtime unloaded itself unexpectedly; correction is off");
            return true;
        }
        return false;
    }
    const uint64_t tick = st.controlTick;
    const ULONGLONG now = GetTickCount64();
    if (tick != lastTick_) {
        lastTick_ = tick;
        lastTickChange_ = now;
        if (s == RtState::Unresponsive) { SetState(RtState::Running, L""); return true; }
    } else if (s == RtState::Running && now - lastTickChange_ > cfg_.wedgeMs) {
        SetState(RtState::Unresponsive, L"the runtime's control thread stopped responding");
        return true;
    }
    return false;
}

}
