#include "app.h"

#include <commctrl.h>
#include <shellapi.h>
#include <stdlib.h>

#include "startup.h"
#include "runtime_hash.h"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")

namespace chr {

const wchar_t kWindowClass[] = L"Chromaless.Panel.v1";
const wchar_t kAppMutex[] = L"Local\\Chromaless.app.v1";
static const int kHotkeyKill = 1;
static const UINT kTrayId = 1;

static std::wstring ExeDir() {
    wchar_t p[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, p, MAX_PATH);
    if (!n || n >= MAX_PATH) return L".";
    wchar_t* s = wcsrchr(p, L'\\');
    if (s) *s = 0;
    return p;
}

static RtFlags FlagsFromSettings(const AppSettings& s) {
    RtFlags f;
    f.active = s.correction != 0;
    f.observeOnly = false;
    f.forcePartial = s.forcePartial != 0;
    f.checkRects = s.checkRects != 0;
    f.reuseUnchanged = s.reuseUnchanged != 0;
    f.sparseTiles = s.sparseTiles != 0;
    f.forceComposition = s.forceComposition != 0;
    f.ctCancel = s.ctCancel != 0;
    return f;
}

bool App::InitRuntime(std::wstring& err) {
    RtConfig cfg;
    const std::wstring dir = ExeDir();
    cfg.sourceDll = dir + L"\\Chromaless.dll";
    cfg.sourceIni = dir + L"\\dwm_offsets.ini";
    cfg.expectedDllSha256 = CHR_RUNTIME_SHA256;
    cfg.targetPidOverride = opt_.testTargetPid;
    cfg.stagingOverride = opt_.testStagingDir;
    rt_.reset(new RuntimeClient(cfg));
    if (!IsProcessElevated()) { err = L"Chromaless is not running as administrator, so it cannot load its runtime into DWM."; return false; }
    return true;
}

void App::Queue(Op op) {
    OpRequest r{op, desired_};
    EnterCriticalSection(&qLock_);
    queue_.push_back(r);
    LeaveCriticalSection(&qLock_);
    pending_++;
    lastOp_ = op;
    SetEvent(opEvent_);
    Refresh();
}

DWORD WINAPI App::WorkerThunk(LPVOID p) {
    ((App*)p)->WorkerMain();
    return 0;
}

void App::WorkerMain() {
    for (;;) {
        WaitForSingleObject(opEvent_, 100);
        OpRequest req{};
        bool have = false, stop = false;
        EnterCriticalSection(&qLock_);
        if (!queue_.empty()) { req = queue_.front(); queue_.pop_front(); have = true; }
        else if (quit_) stop = true;
        LeaveCriticalSection(&qLock_);
        if (stop) break;
        if (have) {
            auto* r = new OpResult{req.op, false, L""};
            if (req.op == Op::Start) r->ok = rt_->Start(req.flags, r->msg);
            else r->ok = rt_->Stop(r->msg);
            if (req.op == Op::StopForEndSession) { delete r; SetEvent(endSessionDone_); continue; }
            if (!PostMessageW(wnd_, WM_APP_OPDONE, 0, (LPARAM)r)) delete r;
            continue;
        }
        if (rt_->Poll()) PostMessageW(wnd_, WM_APP_RTCHANGED, 0, 0);
    }
}

void App::OnOpDone(OpResult* r) {
    std::unique_ptr<OpResult> hold(r);
    pending_--;
    switch (r->op) {
        case Op::Start:
            if (r->ok) {
                SetError(L"");
            } else {
                desired_.active = false;
                SetError(L"Could not activate: " + r->msg);
                Notify(L"Chromaless could not activate", r->msg, true);
            }
            break;
        case Op::Stop:
        case Op::Kill:
            if (r->ok) {
                if (r->op == Op::Kill) {
                    SetError(L"Emergency stop complete: the runtime was unloaded from DWM (confirmed). Turn on Text correction to start again.");
                    Notify(L"Chromaless stopped", L"Emergency stop complete: the runtime was unloaded from DWM.", false);
                }
            } else {
                SetError(L"Stop did not complete: " + r->msg);
                Notify(L"Chromaless: stop did not complete", r->msg, true);
            }
            break;
        case Op::StopForExit:
            if (!r->ok) {
                std::wstring t = L"Chromaless could not confirm that its runtime left DWM:\n\n" + r->msg +
                                 L"\n\nChromaless will now exit. Correction was switched off before exiting.";
                MessageBoxW(wnd_, t.c_str(), L"Chromaless", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
            }
            FinishExit();
            return;
        default: break;
    }
    SyncControlsFromState();
    Refresh();
}

void App::OnCorrectionToggled(bool on) {
    const RtState st = rt_->State();
    if (on && (st == RtState::HookLost || st == RtState::Stuck || st == RtState::Unresponsive)) {
        desired_.active = false;
        SetError(std::wstring(L"Cannot activate while the runtime is in state \"") + RtStateName(st) +
                 L"\". Use KILL to unload it" + (st == RtState::Stuck ? L" (an inert runtime stays until DWM restarts)." : L"."));
        SyncControlsFromState();
        return;
    }
    if (on && !rtInitError_.empty()) { desired_.active = false; SetError(rtInitError_); SyncControlsFromState(); return; }
    desired_.active = on;
    if (on && st != RtState::Running && st != RtState::Starting) {
        SetError(L"");
        Queue(Op::Start);
    } else {
        rt_->ApplyFlags(desired_);
    }
    SyncControlsFromState();
    Refresh();
}

void App::FlagsChanged() {
    rt_->ApplyFlags(desired_);
    Refresh();
}

void App::EmergencyStop(const wchar_t* source) {
    rt_->PassThroughNow();
    desired_.active = false;
    SyncControlsFromState();
    const RtSnapshot s = rt_->Snapshot();
    if (s.haveBlock || s.state == RtState::Starting || Busy()) {
        Queue(Op::Kill);
        SetError(std::wstring(L"Emergency stop (") + source + L"): unloading the runtime from DWM...");
    } else {
        SetError(std::wstring(L"Emergency stop (") + source + L"): nothing was loaded.");
    }
    Refresh();
}

void App::RequestExit() {
    if (exiting_) return;
    exiting_ = true;
    rt_->PassThroughNow();
    const RtSnapshot s = rt_->Snapshot();
    if (s.haveBlock || Busy()) {
        SetError(L"Exiting: unloading the runtime from DWM and waiting for its confirmation...");
        Queue(Op::StopForExit);
    } else {
        FinishExit();
    }
}

void App::FinishExit() {
    DestroyWindow(wnd_);
}

void App::SaveStartupSettings() {
    settings_.correction = desired_.active ? 1 : 0;
    settings_.forceComposition = desired_.forceComposition ? 1 : 0;
    settings_.ctCancel = desired_.ctCancel ? 1 : 0;
    settings_.forcePartial = desired_.forcePartial ? 1 : 0;
    settings_.checkRects = desired_.checkRects ? 1 : 0;
    settings_.reuseUnchanged = desired_.reuseUnchanged ? 1 : 0;
    settings_.sparseTiles = desired_.sparseTiles ? 1 : 0;
    const bool ok = SaveSettings(settings_, opt_.settingsPath.empty() ? nullptr : opt_.settingsPath.c_str());
    SetText(IDC_SAVE_NOTE, ok ? L"Saved. These settings are restored when Chromaless starts." : L"Could not save the settings file.");
    if (!ok) SetError(L"Could not write the settings file (%APPDATA%\\Chromaless\\settings.ini).");
}

void App::SavePrefs() {
    if (!SaveSettings(settings_, opt_.settingsPath.empty() ? nullptr : opt_.settingsPath.c_str()))
        SetError(L"Could not write the settings file (%APPDATA%\\Chromaless\\settings.ini).");
}

void App::SetStartWithWindows(bool on) {
    wchar_t err[256] = L"";
    const bool ok = on ? EnableStartupTask(err, 256) : DisableStartupTask(err, 256);
    if (!ok) SetError(std::wstring(L"Start with Windows: ") + err);
    settings_.startWithWindows = (QueryStartupTask() == StartupState::Present);
    SavePrefs();
    SyncControlsFromState();
}

void App::OnCommand(int id, int code) {
    auto checked = [&](int c) { return SendMessageW(Ctl(c), BM_GETCHECK, 0, 0) == BST_CHECKED; };
    switch (id) {
        case IDC_CORRECTION: if (code == BN_CLICKED) OnCorrectionToggled(checked(IDC_CORRECTION)); break;
        case IDC_FORCECOMP:  if (code == BN_CLICKED) { desired_.forceComposition = checked(id); FlagsChanged(); } break;
        case IDC_CTCANCEL:   if (code == BN_CLICKED) { desired_.ctCancel = checked(id); FlagsChanged(); } break;
        case IDC_OBSERVE:    if (code == BN_CLICKED) { desired_.observeOnly = checked(id); FlagsChanged(); } break;
        case IDC_CHECKRECTS: if (code == BN_CLICKED) { desired_.checkRects = checked(id); FlagsChanged(); } break;
        case IDC_REUSE:      if (code == BN_CLICKED) { desired_.reuseUnchanged = checked(id); FlagsChanged(); } break;
        case IDC_SPARSE:     if (code == BN_CLICKED) { desired_.sparseTiles = checked(id); FlagsChanged(); } break;
        case IDC_PARTIAL:    if (code == BN_CLICKED) { desired_.forcePartial = true; FlagsChanged(); } break;
        case IDC_FULL:       if (code == BN_CLICKED) { desired_.forcePartial = false; FlagsChanged(); } break;
        case IDC_REARM:      if (code == BN_CLICKED) { rt_->Rearm(); Refresh(); } break;
        case IDC_SAVE:       if (code == BN_CLICKED) SaveStartupSettings(); break;
        case IDC_APPLYONSTART: if (code == BN_CLICKED) { settings_.applyOnStart = checked(id); SavePrefs(); } break;
        case IDC_SHOWPANEL:  if (code == BN_CLICKED) { settings_.startMode = checked(id) ? StartMode::Panel : StartMode::Tray; SavePrefs(); } break;
        case IDC_STARTWIN:   if (code == BN_CLICKED) SetStartWithWindows(checked(id)); break;
        case IDC_KILL:       if (code == BN_CLICKED) EmergencyStop(L"KILL button"); break;
        case IDM_OPEN:       ShowPanel(); break;
        case IDM_STATUS:     ShowPanel(2); break;
        case IDM_TOGGLE:     OnCorrectionToggled(!desired_.active); break;
        case IDM_KILL:       EmergencyStop(L"tray menu"); break;
        case IDM_EXIT:       RequestExit(); break;
    }
}

void App::TrayAdd() {
    NOTIFYICONDATAW nd{sizeof nd};
    nd.hWnd = wnd_;
    nd.uID = kTrayId;
    nd.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nd.uCallbackMessage = WM_APP_TRAY;
    nd.hIcon = trayIcons_[(int)trayIconState_];
    wcsncpy_s(nd.szTip, trayTip_.empty() ? L"Chromaless" : trayTip_.c_str(), _TRUNCATE);
    trayAdded_ = Shell_NotifyIconW(NIM_ADD, &nd) != 0;
    if (trayAdded_) {
        nd.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &nd);
    }
}

void App::TrayRemove() {
    if (!trayAdded_) return;
    NOTIFYICONDATAW nd{sizeof nd};
    nd.hWnd = wnd_;
    nd.uID = kTrayId;
    Shell_NotifyIconW(NIM_DELETE, &nd);
    trayAdded_ = false;
}

void App::TrayMenu(POINT pt) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, IDM_OPEN, L"Open Chromaless");
    const RtState st = rt_->State();
    const bool canToggle = !(st == RtState::HookLost || st == RtState::Stuck || st == RtState::Starting ||
                             st == RtState::Stopping || exiting_);
    AppendMenuW(m, MF_STRING | (canToggle ? 0 : MF_GRAYED), IDM_TOGGLE,
                desired_.active ? L"Deactivate correction" : L"Activate correction");
    AppendMenuW(m, MF_STRING, IDM_STATUS, L"Status...");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, IDM_KILL, L"Emergency stop\tCtrl+Alt+K");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (exiting_ ? MF_GRAYED : 0), IDM_EXIT, L"Exit");
    SetMenuDefaultItem(m, IDM_OPEN, FALSE);
    SetForegroundWindow(wnd_);
    TrackPopupMenuEx(m, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | (GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN),
                     pt.x, pt.y, wnd_, nullptr);
    PostMessageW(wnd_, WM_NULL, 0, 0);
    DestroyMenu(m);
}

void App::Notify(const std::wstring& title, const std::wstring& text, bool error) {
    if (!trayAdded_ || IsWindowVisible(wnd_)) return;
    NOTIFYICONDATAW nd{sizeof nd};
    nd.hWnd = wnd_;
    nd.uID = kTrayId;
    nd.uFlags = NIF_INFO;
    nd.dwInfoFlags = error ? NIIF_ERROR : NIIF_INFO;
    wcsncpy_s(nd.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(nd.szInfo, text.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nd);
}

void App::ShowPanel(int tab) {
    if (tab >= 0) SelectTab(tab);
    if (IsIconic(wnd_)) ShowWindow(wnd_, SW_RESTORE);
    else ShowWindow(wnd_, SW_SHOW);
    SetForegroundWindow(wnd_);
    Refresh();
}

void App::HidePanel() {
    ShowWindow(wnd_, SW_HIDE);
}

LRESULT CALLBACK App::StaticWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    App* a = (App*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (m == WM_NCCREATE) {
        a = (App*)((CREATESTRUCTW*)l)->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)a);
        a->wnd_ = h;
    }
    return a ? a->WndProc(h, m, w, l) : DefWindowProcW(h, m, w, l);
}

LRESULT App::WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == taskbarCreatedMsg_ && taskbarCreatedMsg_) {
        trayAdded_ = false;
        TrayAdd();
        return 0;
    }
    switch (m) {
        case WM_COMMAND: OnCommand(LOWORD(w), HIWORD(w)); return 0;
        case WM_NOTIFY: {
            auto* nm = (NMHDR*)l;
            if (nm->idFrom == IDC_TAB && nm->code == TCN_SELCHANGE) SelectTab(TabCtrl_GetCurSel(tab_));
            return 0;
        }
        case WM_TIMER: Refresh(); return 0;
        case WM_HOTKEY: if (w == kHotkeyKill) EmergencyStop(L"Ctrl+Alt+K"); return 0;
        case WM_APP_TRAY:
            switch (LOWORD(l)) {
                case NIN_SELECT: case NIN_KEYSELECT: case WM_LBUTTONDBLCLK: ShowPanel(); break;
                case WM_CONTEXTMENU: TrayMenu(POINT{(short)LOWORD(w), (short)HIWORD(w)}); break;
            }
            return 0;
        case WM_APP_SHOW: ShowPanel(); return 0;
        case WM_APP_OPDONE: OnOpDone((OpResult*)l); return 0;
        case WM_APP_RTCHANGED: {
            const RtSnapshot s = rt_->Snapshot();
            if (s.state != lastNotifiedState_) {
                if (s.state == RtState::HookLost || s.state == RtState::TargetExited || s.state == RtState::Stuck ||
                    s.state == RtState::Unresponsive || s.state == RtState::Failed) {
                    desired_.active = false;
                    SetError(s.error);
                    Notify(std::wstring(L"Chromaless: ") + RtStateName(s.state), s.error, true);
                }
                lastNotifiedState_ = s.state;
            }
            SyncControlsFromState();
            Refresh();
            return 0;
        }
        case WM_CLOSE: HidePanel(); return 0;
        case WM_QUERYENDSESSION: return TRUE;
        case WM_ENDSESSION:
            if (w) {
                rt_->PassThroughNow();
                if (rt_->Snapshot().haveBlock) {
                    ResetEvent(endSessionDone_);
                    Queue(Op::StopForEndSession);
                    WaitForSingleObject(endSessionDone_, 6000);
                }
            }
            return 0;
        case WM_DPICHANGED: {
            dpi_ = HIWORD(w);
            const RECT* r = (const RECT*)l;
            DestroyFonts();
            CreateFonts();
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            Layout();
            return 0;
        }
        case WM_DESTROY:
            KillTimer(h, 1);
            if (hotkeyOk_) UnregisterHotKey(h, kHotkeyKill);
            TrayRemove();
            PostQuitMessage(0);
            return 0;
    }
    bool handled = false;
    LRESULT r = PanelMessage(h, m, w, l, &handled);
    return handled ? r : DefWindowProcW(h, m, w, l);
}

int App::Run(HINSTANCE inst, const LaunchOptions& opt) {
    inst_ = inst;
    opt_ = opt;

    HANDLE mutex = CreateMutexW(nullptr, FALSE, kAppMutex);
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        for (int i = 0; i < 50; i++) {
            if (HWND other = FindWindowW(kWindowClass, nullptr)) { PostMessageW(other, WM_APP_SHOW, 0, 0); break; }
            Sleep(100);
        }
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_TAB_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    const wchar_t* sp = opt_.settingsPath.empty() ? nullptr : opt_.settingsPath.c_str();
    wchar_t defPath[MAX_PATH] = L"";
    const bool firstRun = sp ? GetFileAttributesW(sp) == INVALID_FILE_ATTRIBUTES
                             : (DefaultSettingsPath(defPath, MAX_PATH) && GetFileAttributesW(defPath) == INVALID_FILE_ATTRIBUTES);
    if (!LoadSettings(settings_, sp)) settings_ = AppSettings{};
    if (firstRun && opt_.testTargetPid == 0) SaveSettings(settings_, sp);
    settings_.startWithWindows = (QueryStartupTask() == StartupState::Present);
    desired_ = FlagsFromSettings(settings_);
    desired_.active = false;

    InitializeCriticalSection(&qLock_);
    opEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    endSessionDone_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!InitRuntime(rtInitError_)) {   }
    for (int i = 0; i < 4; i++) trayIcons_[i] = CreateStateIcon((IconState)i, GetSystemMetrics(SM_CXSMICON));

    if (!CreateMainWindow()) return 1;
    taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");
    ChangeWindowMessageFilterEx(wnd_, taskbarCreatedMsg_, MSGFLT_ALLOW, nullptr);
    hotkeyOk_ = RegisterHotKey(wnd_, kHotkeyKill, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'K') != 0;
    if (!hotkeyOk_) warnText_ = L"Ctrl+Alt+K is registered by another program: use the KILL button or the tray menu for an emergency stop.";
    if (!rtInitError_.empty()) warnText_ = rtInitError_;
    SetError(L"");
    TrayAdd();
    worker_ = CreateThread(nullptr, 0, WorkerThunk, this, 0, nullptr);
    SetTimer(wnd_, 1, 250, nullptr);
    SyncControlsFromState();
    Refresh();

    if (settings_.applyOnStart && settings_.correction && rtInitError_.empty()) {
        desired_.active = true;
        SyncControlsFromState();
        Queue(Op::Start);
    }
    if (settings_.startMode == StartMode::Panel) ShowPanel();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(wnd_, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    EnterCriticalSection(&qLock_);
    quit_ = true;
    LeaveCriticalSection(&qLock_);
    SetEvent(opEvent_);
    if (worker_) { WaitForSingleObject(worker_, 15000); CloseHandle(worker_); }
    for (MSG m2; PeekMessageW(&m2, nullptr, WM_APP_OPDONE, WM_APP_OPDONE, PM_REMOVE);) delete (OpResult*)m2.lParam;
    rt_.reset();
    for (HICON& i : trayIcons_) if (i) { DestroyIcon(i); i = nullptr; }
    if (appIconBig_) DestroyIcon(appIconBig_);
    if (appIconSmall_) DestroyIcon(appIconSmall_);
    DestroyFonts();
    if (bgBrush_) DeleteObject(bgBrush_);
    CloseHandle(opEvent_);
    CloseHandle(endSessionDone_);
    DeleteCriticalSection(&qLock_);
    CoUninitialize();
    CloseHandle(mutex);
    return 0;
}

}

static bool ArgValue(int argc, wchar_t** argv, const wchar_t* name, std::wstring& out) {
    for (int i = 1; i + 1 < argc; i++)
        if (_wcsicmp(argv[i], name) == 0) { out = argv[i + 1]; return true; }
    return false;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    chr::LaunchOptions opt;
#ifdef CHR_VERIFICATION_BUILD
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring v;
    if (argv) {
        if (ArgValue(argc, argv, L"--test-target", v)) opt.testTargetPid = wcstoul(v.c_str(), nullptr, 10);
        ArgValue(argc, argv, L"--test-stage", opt.testStagingDir);
        ArgValue(argc, argv, L"--test-settings", opt.settingsPath);
        LocalFree(argv);
    }
#else
    (void)&ArgValue;
#endif
    static chr::App app;
    return app.Run(inst, opt);
}
