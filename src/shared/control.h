#pragma once
#include <stddef.h>
#include <stdint.h>

#define CHR_CONTROL_MAGIC   0x4D524843u
#define CHR_CONTROL_VERSION 1u
#define CHR_MAX_PATH        260

static const wchar_t kChrMappingName[] = L"Local\\Chromaless.control.v1";
static const wchar_t kChrRuntimeMutex[] = L"Local\\Chromaless.runtime.v1";

#pragma pack(push, 4)

enum ChrInitStage : uint32_t {
    CHR_INIT_NONE = 0,
    CHR_INIT_CONTROL_OPEN,
    CHR_INIT_OFFSETS_LOADED,
    CHR_INIT_VERIFIED,
    CHR_INIT_MH_INIT,
    CHR_INIT_MH_CREATED,
    CHR_INIT_HOOKED,
    CHR_INIT_FAILED = 100,
};

enum ChrSkip : int32_t {
    CHR_OK = 0,
    CHR_SKIP_INACTIVE,
    CHR_SKIP_UNLOADING,
    CHR_SKIP_NO_BACKBUFFER,
    CHR_SKIP_HW_PROTECTED,
    CHR_SKIP_ENGINE,
};

enum ChrUnloadState : uint32_t {
    CHR_UNLOAD_NONE = 0,
    CHR_UNLOAD_DRAINING,
    CHR_UNLOAD_DONE,
    CHR_UNLOAD_STUCK,
};

struct ChrSettings {
    int32_t ctCancel;
    int32_t reserved[7];
};

struct ChrStatus {
    uint32_t initStage;
    uint32_t dwmcoreVerified;
    uint32_t hooked;
    uint32_t ran;
    uint32_t fullWrite;
    uint32_t rects;
    uint32_t writeRects;
    uint32_t pad0;
    uint64_t violations;
    uint64_t presentsSeen;
    uint64_t presentsCorrected;
    int32_t  lastSkipReason;
    uint32_t bbWidth, bbHeight, bbFormat, bbMisc, bbBind;
    char     message[128];
    uint32_t compHook;
    char     compMessage[96];
    volatile uint64_t overlaysQueries;
    volatile uint64_t overlaysForcedOff;
    uint64_t protectedPresents;
    uint64_t gpuNsTotal;
    uint64_t gpuSamples;
    uint32_t gpuUsLast;
    uint32_t pad1;
    uint64_t framesReused;
    uint64_t framesRecomputed;
    uint64_t framesSparse;
    volatile uint64_t controlTick;
    uint32_t hookIntact;
    uint32_t unloadState;
    uint32_t dwmcoreTimeDateStamp, dwmcoreSizeOfImage;
};

struct ChrControl {
    uint32_t magic;
    uint32_t version;
    uint32_t size;
    volatile uint32_t active;
    volatile uint32_t observeOnly;
    volatile uint32_t unloadRequest;
    volatile uint32_t forcePartial;
    volatile uint32_t checkRects;
    volatile uint32_t reuseUnchanged;
    volatile uint32_t sparseTiles;
    volatile uint32_t forceComposition;
    volatile uint32_t compSuspended;
    volatile uint32_t seq;
    ChrSettings settings;
    uint64_t hostProcess;
    wchar_t offsetsPath[CHR_MAX_PATH];
    volatile uint64_t heartbeat;
    ChrStatus status;
};

#pragma pack(pop)

static_assert(sizeof(ChrSettings) == 32, "ChrSettings layout");
static_assert(offsetof(ChrControl, settings) == 52, "ChrControl layout");
static_assert(offsetof(ChrControl, hostProcess) == 84, "ChrControl layout");
static_assert(offsetof(ChrControl, offsetsPath) == 92, "ChrControl layout");
static_assert(offsetof(ChrControl, status) == 92 + 2 * CHR_MAX_PATH + 8, "ChrControl layout");
static_assert(offsetof(ChrStatus, violations) == 32, "ChrStatus layout");
