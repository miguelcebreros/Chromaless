#pragma once
#include <windows.h>
#include <deque>
#include <memory>
#include <string>

#include "icons.h"
#include "runtime_client.h"
#include "settings.h"

namespace chr {

enum : UINT {
    WM_APP_TRAY = WM_APP + 1,
    WM_APP_SHOW,
    WM_APP_OPDONE,
    WM_APP_RTCHANGED,
};

enum CtlId : int {
    IDC_TAB = 100,
    IDC_STATE_TITLE, IDC_STATE_DETAIL, IDC_ERROR, IDC_GPU_VALUE, IDC_GPU_LABEL,
    IDC_CORRECTION, IDC_FORCECOMP, IDC_CTCANCEL, IDC_PROTECTED, IDC_REARM,
    IDC_STARTUP_GROUP, IDC_APPLYONSTART, IDC_STARTWIN, IDC_SHOWPANEL, IDC_SAVE, IDC_SAVE_NOTE,
    IDC_KILL, IDC_KILL_NOTE,
    IDC_ADV_INTRO, IDC_OBSERVE, IDC_CHECKRECTS, IDC_REUSE, IDC_SPARSE, IDC_WRITE_GROUP, IDC_PARTIAL, IDC_FULL,
    IDC_ADV_NOTE,
    IDC_STATUS_TEXT,
};

enum MenuId : int { IDM_OPEN = 1000, IDM_TOGGLE, IDM_STATUS, IDM_KILL, IDM_EXIT };

enum class Op { Start, Stop, Kill, StopForExit, StopForEndSession };

struct OpRequest { Op op; RtFlags flags; };
struct OpResult { Op op; bool ok; std::wstring msg; };

struct LaunchOptions {
    std::wstring settingsPath;
    DWORD testTargetPid = 0;
    std::wstring testStagingDir;
};

class App {
public:
    int Run(HINSTANCE inst, const LaunchOptions& opt);

    LRESULT WndProc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK StaticWndProc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK PageWndProc(HWND, UINT, WPARAM, LPARAM);

private:
    bool InitRuntime(std::wstring& err);
    void Queue(Op op);
    static DWORD WINAPI WorkerThunk(LPVOID p);
    void WorkerMain();
    void OnOpDone(OpResult* r);
    void OnCommand(int id, int code);
    void OnCorrectionToggled(bool on);
    void FlagsChanged();
    void EmergencyStop(const wchar_t* source);
    void RequestExit();
    void FinishExit();
    void ShowPanel(int tab = -1);
    void HidePanel();
    void TrayAdd();
    void TrayUpdate(bool force);
    void TrayRemove();
    void TrayMenu(POINT pt);
    void Notify(const std::wstring& title, const std::wstring& text, bool error);
    void SaveStartupSettings();
    void SavePrefs();
    void SetStartWithWindows(bool on);
    bool Busy() const { return pending_ > 0; }

    LRESULT PanelMessage(HWND, UINT, WPARAM, LPARAM, bool* handled);
    bool CreateMainWindow();
    void CreateFonts();
    void DestroyFonts();
    void BuildControls();
    void Layout();
    void SelectTab(int i);
    void Refresh();
    void SyncControlsFromState();
    std::wstring StatusText(const RtSnapshot& s) const;
    struct UiState { IconState icon; std::wstring title, detail; COLORREF color; };
    UiState ComputeUiState(const RtSnapshot& s) const;
    void UpdateGpu(const RtSnapshot& s);
    HWND Ctl(int id) const;
    void SetText(int id, const std::wstring& t);
    int Dip(int v) const { return MulDiv(v, dpi_, 96); }
    void SetError(const std::wstring& e);

    HINSTANCE inst_ = nullptr;
    LaunchOptions opt_;
    HWND wnd_ = nullptr, tab_ = nullptr, page_[3] = {};
    int curTab_ = 0;
    UINT dpi_ = 96;
    HFONT fontBase_ = nullptr, fontBold_ = nullptr, fontTitle_ = nullptr, fontBig_ = nullptr, fontMono_ = nullptr;
    HBRUSH bgBrush_ = nullptr;
    COLORREF titleColor_ = 0;
    std::wstring errorText_;
    std::wstring warnText_;

    AppSettings settings_;
    RtFlags desired_;
    std::unique_ptr<RuntimeClient> rt_;
    std::wstring rtInitError_;

    HANDLE worker_ = nullptr, opEvent_ = nullptr, endSessionDone_ = nullptr;
    CRITICAL_SECTION qLock_;
    std::deque<OpRequest> queue_;
    bool quit_ = false;
    int pending_ = 0;
    Op lastOp_ = Op::Stop;

    bool exiting_ = false;
    bool hotkeyOk_ = false;
    UINT taskbarCreatedMsg_ = 0;
    bool trayAdded_ = false;
    IconState trayIconState_ = IconState::Idle;
    std::wstring trayTip_;
    HICON trayIcons_[4] = {}, appIconBig_ = nullptr, appIconSmall_ = nullptr;
    RtState lastNotifiedState_ = RtState::Stopped;
    std::wstring lastStatusText_;

    struct GpuSample { ULONGLONG t; uint64_t ns, n; };
    std::deque<GpuSample> gpuHist_;
    double gpuMsWindow_ = -1, gpuMsAvg_ = -1;
    uint32_t gpuUsLast_ = 0;
};

extern const wchar_t kWindowClass[];
extern const wchar_t kAppMutex[];

}
