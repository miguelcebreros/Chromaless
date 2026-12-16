#pragma once
#include <windows.h>
#include <stdint.h>
#include <string>

#include "../shared/control.h"
#include "integrity.h"
#include "target.h"

namespace chr {

enum class RtState { Stopped, Starting, Running, Stopping, Failed, HookLost, TargetExited, Stuck, Unresponsive };
const wchar_t* RtStateName(RtState s);

struct RtFlags {
    bool active = false;
    bool observeOnly = false;
    bool forcePartial = true;
    bool checkRects = true;
    bool reuseUnchanged = true;
    bool sparseTiles = true;
    bool forceComposition = true;
    bool ctCancel = true;
};

struct RtSnapshot {
    RtState state = RtState::Stopped;
    std::wstring error;
    bool haveBlock = false;
    RtFlags flags;
    bool compSuspended = false;
    uint64_t heartbeat = 0;
    ChrStatus status{};
    DWORD targetPid = 0;
    std::wstring stagedDir, dllSha256, iniSha256;
    uint64_t correctedAtStart = 0;
};

struct RtConfig {
    std::wstring sourceDll;
    std::wstring sourceIni;
    std::wstring expectedDllSha256;
    std::wstring stagingOverride;
    DWORD targetPidOverride = 0;
    DWORD loadTimeoutMs = 15000;
    DWORD initTimeoutMs = 10000;
    DWORD unloadTimeoutMs = 8000;
    DWORD moduleGoneTimeoutMs = 5000;
    DWORD wedgeMs = 3000;
};

class RuntimeClient {
public:
    explicit RuntimeClient(const RtConfig& cfg);
    ~RuntimeClient();
    RuntimeClient(const RuntimeClient&) = delete;
    RuntimeClient& operator=(const RuntimeClient&) = delete;

    bool Start(const RtFlags& flags, std::wstring& err);

    bool Stop(std::wstring& msg);

    bool Poll();

    void ApplyFlags(const RtFlags& f);
    void PassThroughNow();
    void Rearm();
    RtSnapshot Snapshot() const;
    RtState State() const;

private:
    void SetState(RtState s, const std::wstring& err);
    bool CreateBlock(const std::wstring& readerSid, std::wstring& err);
    void DestroyBlock();
    void WriteFlagsLocked(const RtFlags& f);
    bool WaitModuleGone(DWORD ms);
    void FinishFailedLoad();

    RtConfig cfg_;
    mutable SRWLOCK lock_ = SRWLOCK_INIT;
    HANDLE mapping_ = nullptr;
    ChrControl* ctl_ = nullptr;
    RtState state_ = RtState::Stopped;
    std::wstring error_;
    TargetProcess target_;
    StagedRuntime staged_;
    uint64_t remoteHost_ = 0;
    uint64_t lastTick_ = 0;
    ULONGLONG lastTickChange_ = 0;
    uint64_t correctedAtStart_ = 0;
};

}
