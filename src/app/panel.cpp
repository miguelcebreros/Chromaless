#include "app.h"

#include <commctrl.h>
#include <stdio.h>
#include <uxtheme.h>

#include "resource.h"

#pragma comment(lib, "uxtheme.lib")

namespace chr {

namespace {

const wchar_t kPageClass[] = L"Chromaless.Page.v1";
const int kClientW = 460, kClientH = 600;

std::wstring Num(uint64_t v) {
    wchar_t b[32];
    swprintf_s(b, L"%llu", (unsigned long long)v);
    std::wstring s = b, r;
    int c = 0;
    for (int i = (int)s.size() - 1; i >= 0; i--) {
        r.insert(r.begin(), s[i]);
        if (++c % 3 == 0 && i > 0) r.insert(r.begin(), L',');
    }
    return r;
}

const wchar_t* FormatName(uint32_t f) {
    switch (f) {
        case 0: return L"unknown";
        case 10: return L"R16G16B16A16_FLOAT";
        case 24: return L"R10G10B10A2_UNORM";
        case 28: return L"R8G8B8A8_UNORM";
        case 29: return L"R8G8B8A8_UNORM_SRGB";
        case 87: return L"B8G8R8A8_UNORM";
        case 91: return L"B8G8R8A8_UNORM_SRGB";
        default: return L"";
    }
}

const wchar_t* SkipName(int32_t s) {
    switch (s) {
        case CHR_OK: return L"ok";
        case CHR_SKIP_INACTIVE: return L"inactive (pass-through)";
        case CHR_SKIP_UNLOADING: return L"unloading / hook not intact";
        case CHR_SKIP_NO_BACKBUFFER: return L"back buffer not reachable";
        case CHR_SKIP_HW_PROTECTED: return L"protected (DRM) content, passed through";
        case CHR_SKIP_ENGINE: return L"engine skipped";
    }
    return L"?";
}

const wchar_t* StageName(uint32_t s) {
    switch (s) {
        case CHR_INIT_NONE: return L"0 loaded";
        case CHR_INIT_CONTROL_OPEN: return L"1 control block open";
        case CHR_INIT_OFFSETS_LOADED: return L"2 offsets loaded";
        case CHR_INIT_VERIFIED: return L"3 dwmcore verified";
        case CHR_INIT_MH_INIT: return L"4 hook engine ready";
        case CHR_INIT_MH_CREATED: return L"5 detour created";
        case CHR_INIT_HOOKED: return L"6 hooked";
        case CHR_INIT_FAILED: return L"FAILED";
    }
    return L"?";
}

std::wstring Ascii(const char* s, size_t cap) {
    std::wstring w;
    for (size_t i = 0; i < cap && s[i]; i++) w += (wchar_t)(unsigned char)s[i];
    return w;
}

}

HWND App::Ctl(int id) const {
    for (HWND p : page_) if (p) if (HWND c = GetDlgItem(p, id)) return c;
    return GetDlgItem(wnd_, id);
}

void App::SetText(int id, const std::wstring& t) {
    HWND c = Ctl(id);
    if (!c) return;
    wchar_t cur[2048];
    GetWindowTextW(c, cur, 2048);
    if (t != cur) SetWindowTextW(c, t.c_str());
}

void App::SetError(const std::wstring& e) {
    errorText_ = e;
    if (wnd_) { SetText(IDC_ERROR, e.empty() ? warnText_ : e); InvalidateRect(Ctl(IDC_ERROR), nullptr, TRUE); }
}

void App::CreateFonts() {
    NONCLIENTMETRICSW ncm{sizeof ncm};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0, dpi_);
    LOGFONTW lf = ncm.lfMessageFont;
    fontBase_ = CreateFontIndirectW(&lf);
    LOGFONTW b = lf; b.lfWeight = FW_SEMIBOLD;
    fontBold_ = CreateFontIndirectW(&b);
    LOGFONTW t = lf; t.lfHeight = lf.lfHeight * 17 / 10; t.lfWeight = FW_SEMIBOLD;
    fontTitle_ = CreateFontIndirectW(&t);
    LOGFONTW g = lf; g.lfHeight = lf.lfHeight * 24 / 10; g.lfWeight = FW_SEMIBOLD;
    fontBig_ = CreateFontIndirectW(&g);
    LOGFONTW m = lf; wcscpy_s(m.lfFaceName, L"Consolas"); m.lfHeight = lf.lfHeight;
    fontMono_ = CreateFontIndirectW(&m);
}

void App::DestroyFonts() {
    for (HFONT* f : {&fontBase_, &fontBold_, &fontTitle_, &fontBig_, &fontMono_})
        if (*f) { DeleteObject(*f); *f = nullptr; }
}

bool App::CreateMainWindow() {
    bgBrush_ = CreateSolidBrush(GetSysColor(COLOR_WINDOW));
    appIconBig_ = (HICON)LoadImageW(inst_, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    appIconSmall_ = (HICON)LoadImageW(inst_, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);

    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = StaticWndProc;
    wc.hInstance = inst_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = bgBrush_;
    wc.lpszClassName = kWindowClass;
    wc.hIcon = appIconBig_;
    wc.hIconSm = appIconSmall_;
    if (!RegisterClassExW(&wc)) return false;
    WNDCLASSEXW pc{sizeof pc};
    pc.lpfnWndProc = PageWndProc;
    pc.hInstance = inst_;
    pc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    pc.hbrBackground = bgBrush_;
    pc.lpszClassName = kPageClass;
    if (!RegisterClassExW(&pc)) return false;

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    if (!CreateWindowExW(WS_EX_CONTROLPARENT, kWindowClass, L"Chromaless", style, CW_USEDEFAULT, CW_USEDEFAULT, 100, 100,
                         nullptr, nullptr, inst_, this))
        return false;
    dpi_ = GetDpiForWindow(wnd_);
    CreateFonts();
    RECT r{0, 0, Dip(kClientW), Dip(kClientH)};
    AdjustWindowRectExForDpi(&r, style, FALSE, WS_EX_CONTROLPARENT, dpi_);
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    const int w = r.right - r.left, h = r.bottom - r.top;
    SetWindowPos(wnd_, nullptr, wa.left + (wa.right - wa.left - w) / 2, wa.top + (wa.bottom - wa.top - h) / 2, w, h,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    BuildControls();
    Layout();
    return true;
}

LRESULT CALLBACK App::PageWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_COMMAND: case WM_NOTIFY: case WM_CTLCOLORSTATIC: case WM_CTLCOLORBTN: case WM_CTLCOLOREDIT:
        case WM_DRAWITEM:
            return SendMessageW(GetParent(h), m, w, l);
    }
    return DefWindowProcW(h, m, w, l);
}

void App::BuildControls() {
    tab_ = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP, 0, 0, 10, 10,
                           wnd_, (HMENU)(INT_PTR)IDC_TAB, inst_, nullptr);
    const wchar_t* names[3] = {L"Correction", L"Advanced", L"Status"};
    for (int i = 0; i < 3; i++) {
        TCITEMW ti{TCIF_TEXT};
        ti.pszText = (LPWSTR)names[i];
        TabCtrl_InsertItem(tab_, i, &ti);
        page_[i] = CreateWindowExW(WS_EX_CONTROLPARENT, kPageClass, L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 10, 10, wnd_,
                                   nullptr, inst_, nullptr);
    }
    SetWindowPos(tab_, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    auto mk =[&](int page, const wchar_t* cls, const wchar_t* text, DWORD style, int id) {
        return CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, page_[page],
                               (HMENU)(INT_PTR)id, inst_, nullptr);
    };
    const DWORD chk = BS_AUTOCHECKBOX | WS_TABSTOP, st = SS_LEFT | SS_NOPREFIX;
    mk(0, L"STATIC", L"", st, IDC_STATE_TITLE);
    mk(0, L"STATIC", L"", st, IDC_STATE_DETAIL);
    mk(0, L"STATIC", L"", st, IDC_ERROR);
    mk(0, L"STATIC", L"-", st, IDC_GPU_VALUE);
    mk(0, L"STATIC", L"Correction GPU cost per corrected frame", st, IDC_GPU_LABEL);
    mk(0, L"BUTTON", L"Text correction", chk, IDC_CORRECTION);
    mk(0, L"BUTTON", L"Force composition (correct scrolling content DWM would otherwise send to an overlay)", chk | BS_MULTILINE, IDC_FORCECOMP);
    mk(0, L"BUTTON", L"ClearType colour removal", chk, IDC_CTCANCEL);
    mk(0, L"STATIC", L"", st, IDC_PROTECTED);
    mk(0, L"BUTTON", L"Re-arm", BS_PUSHBUTTON | WS_TABSTOP, IDC_REARM);
    mk(0, L"BUTTON", L"Startup", BS_GROUPBOX, IDC_STARTUP_GROUP);
    mk(0, L"BUTTON", L"Apply on start (start correction with the saved settings)", chk, IDC_APPLYONSTART);
    mk(0, L"BUTTON", L"Start with Windows", chk, IDC_STARTWIN);
    mk(0, L"BUTTON", L"Show this panel when Chromaless starts", chk, IDC_SHOWPANEL);
    mk(0, L"BUTTON", L"Save as startup settings", BS_PUSHBUTTON | WS_TABSTOP, IDC_SAVE);
    mk(0, L"STATIC", L"", st, IDC_SAVE_NOTE);
    mk(0, L"BUTTON", L"KILL", BS_OWNERDRAW | WS_TABSTOP, IDC_KILL);
    mk(0, L"STATIC", L"Emergency stop: switches correction off at once and unloads the runtime from DWM. "
                     L"Hotkey: Ctrl+Alt+K (works while the panel is hidden).", st, IDC_KILL_NOTE);
    mk(1, L"STATIC", L"These change how the correction runs. They apply immediately; \"Save as startup settings\" on "
                     L"the Correction tab keeps them.", st, IDC_ADV_INTRO);
    mk(1, L"BUTTON", L"Observe-only (hook stays installed, no pixels are written)", chk, IDC_OBSERVE);
    mk(1, L"BUTTON", L"Dirty-rect check", chk, IDC_CHECKRECTS);
    mk(1, L"BUTTON", L"Reuse unchanged frames", chk, IDC_REUSE);
    mk(1, L"BUTTON", L"Sparse tiles", chk, IDC_SPARSE);
    mk(1, L"BUTTON", L"Write mode", BS_GROUPBOX, IDC_WRITE_GROUP);
    mk(1, L"BUTTON", L"Partial (only regions DWM reports as changed)", BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, IDC_PARTIAL);
    mk(1, L"BUTTON", L"Full (rewrite the whole frame every present)", BS_AUTORADIOBUTTON, IDC_FULL);
    mk(1, L"STATIC",
       L"Dirty-rect check verifies DWM's changed regions and rewrites everything when they missed a change.\r\n\r\n"
       L"Reuse unchanged frames copies the previous corrected frame when nothing changed (same output, less GPU). "
       L"Needs partial write and the dirty-rect check.\r\n\r\n"
       L"Sparse tiles recomputes only changed 16x16 tiles (same output, less GPU). Needs partial write and the "
       L"dirty-rect check.\r\n\r\n"
       L"Observe-only keeps the hook installed and counts presents without touching any pixel.", st, IDC_ADV_NOTE);
    mk(2, L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL | WS_VSCROLL | WS_HSCROLL | WS_TABSTOP, IDC_STATUS_TEXT);

    EnumChildWindows(wnd_, [](HWND c, LPARAM p) -> BOOL { SendMessageW(c, WM_SETFONT, (WPARAM)((App*)p)->fontBase_, FALSE); return TRUE; }, (LPARAM)this);
    SendMessageW(Ctl(IDC_STATE_TITLE), WM_SETFONT, (WPARAM)fontTitle_, FALSE);
    SendMessageW(Ctl(IDC_GPU_VALUE), WM_SETFONT, (WPARAM)fontBig_, FALSE);
    SendMessageW(Ctl(IDC_CORRECTION), WM_SETFONT, (WPARAM)fontBold_, FALSE);
    SendMessageW(Ctl(IDC_KILL), WM_SETFONT, (WPARAM)fontBold_, FALSE);
    SendMessageW(Ctl(IDC_STATUS_TEXT), WM_SETFONT, (WPARAM)fontMono_, FALSE);
    SelectTab(0);
}

void App::Layout() {
    if (!tab_) return;
    EnumChildWindows(wnd_, [](HWND c, LPARAM p) -> BOOL { SendMessageW(c, WM_SETFONT, (WPARAM)((App*)p)->fontBase_, FALSE); return TRUE; }, (LPARAM)this);
    SendMessageW(Ctl(IDC_STATE_TITLE), WM_SETFONT, (WPARAM)fontTitle_, FALSE);
    SendMessageW(Ctl(IDC_GPU_VALUE), WM_SETFONT, (WPARAM)fontBig_, FALSE);
    SendMessageW(Ctl(IDC_CORRECTION), WM_SETFONT, (WPARAM)fontBold_, FALSE);
    SendMessageW(Ctl(IDC_KILL), WM_SETFONT, (WPARAM)fontBold_, FALSE);
    SendMessageW(Ctl(IDC_STATUS_TEXT), WM_SETFONT, (WPARAM)fontMono_, FALSE);

    RECT cr; GetClientRect(wnd_, &cr);
    const int m = Dip(8);
    MoveWindow(tab_, m, m, cr.right - 2 * m, cr.bottom - 2 * m, FALSE);
    RECT pr{m, m, cr.right - m, cr.bottom - m};
    TabCtrl_AdjustRect(tab_, FALSE, &pr);
    for (HWND p : page_) MoveWindow(p, pr.left, pr.top, pr.right - pr.left, pr.bottom - pr.top, FALSE);
    const int W = pr.right - pr.left, H = pr.bottom - pr.top, x = Dip(12), cw = W - 2 * x;
    auto put = [&](int id, int px, int py, int w, int h) { MoveWindow(Ctl(id), px, py, w, h, FALSE); };

    int y = Dip(10);
    put(IDC_STATE_TITLE, x, y, cw, Dip(30)); y += Dip(32);
    put(IDC_STATE_DETAIL, x, y, cw, Dip(34)); y += Dip(36);
    put(IDC_ERROR, x, y, cw, Dip(48)); y += Dip(52);
    put(IDC_GPU_VALUE, x, y, Dip(130), Dip(40));
    put(IDC_GPU_LABEL, x + Dip(136), y + Dip(4), cw - Dip(136), Dip(36)); y += Dip(48);
    put(IDC_CORRECTION, x, y, cw, Dip(24)); y += Dip(28);
    put(IDC_FORCECOMP, x, y, cw, Dip(36)); y += Dip(38);
    put(IDC_CTCANCEL, x, y, cw, Dip(24)); y += Dip(30);
    put(IDC_PROTECTED, x, y + Dip(2), cw - Dip(96), Dip(34));
    put(IDC_REARM, x + cw - Dip(88), y, Dip(88), Dip(28)); y += Dip(42);
    put(IDC_STARTUP_GROUP, x, y, cw, Dip(140));
    put(IDC_APPLYONSTART, x + Dip(12), y + Dip(22), cw - Dip(24), Dip(22));
    put(IDC_STARTWIN, x + Dip(12), y + Dip(46), cw - Dip(24), Dip(22));
    put(IDC_SHOWPANEL, x + Dip(12), y + Dip(70), cw - Dip(24), Dip(22));
    put(IDC_SAVE, x + Dip(12), y + Dip(100), Dip(170), Dip(28));
    put(IDC_SAVE_NOTE, x + Dip(190), y + Dip(100), cw - Dip(202), Dip(32)); y += Dip(152);
    put(IDC_KILL, x, y, Dip(110), Dip(44));
    put(IDC_KILL_NOTE, x + Dip(122), y, cw - Dip(122), Dip(48));

    y = Dip(10);
    put(IDC_ADV_INTRO, x, y, cw, Dip(36)); y += Dip(44);
    put(IDC_OBSERVE, x, y, cw, Dip(24)); y += Dip(28);
    put(IDC_CHECKRECTS, x, y, cw, Dip(24)); y += Dip(28);
    put(IDC_REUSE, x, y, cw, Dip(24)); y += Dip(28);
    put(IDC_SPARSE, x, y, cw, Dip(24)); y += Dip(34);
    put(IDC_WRITE_GROUP, x, y, cw, Dip(78));
    put(IDC_PARTIAL, x + Dip(12), y + Dip(22), cw - Dip(24), Dip(22));
    put(IDC_FULL, x + Dip(12), y + Dip(46), cw - Dip(24), Dip(22)); y += Dip(90);
    put(IDC_ADV_NOTE, x, y, cw, H - y - Dip(8));

    put(IDC_STATUS_TEXT, Dip(6), Dip(6), W - Dip(12), H - Dip(12));
    InvalidateRect(wnd_, nullptr, TRUE);
}

void App::SelectTab(int i) {
    if (i < 0 || i > 2) return;
    curTab_ = i;
    TabCtrl_SetCurSel(tab_, i);
    for (int k = 0; k < 3; k++) ShowWindow(page_[k], k == i ? SW_SHOW : SW_HIDE);
    lastStatusText_.clear();
    Refresh();
}

void App::SyncControlsFromState() {
    if (!wnd_) return;
    auto setc = [&](int id, bool on) { SendMessageW(Ctl(id), BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); };
    setc(IDC_CORRECTION, desired_.active);
    setc(IDC_FORCECOMP, desired_.forceComposition);
    setc(IDC_CTCANCEL, desired_.ctCancel);
    setc(IDC_OBSERVE, desired_.observeOnly);
    setc(IDC_CHECKRECTS, desired_.checkRects);
    setc(IDC_REUSE, desired_.reuseUnchanged);
    setc(IDC_SPARSE, desired_.sparseTiles);
    setc(IDC_PARTIAL, desired_.forcePartial);
    setc(IDC_FULL, !desired_.forcePartial);
    setc(IDC_APPLYONSTART, settings_.applyOnStart);
    setc(IDC_STARTWIN, settings_.startWithWindows);
    setc(IDC_SHOWPANEL, settings_.startMode == StartMode::Panel);
    const RtState st = rt_ ? rt_->State() : RtState::Stopped;
    const bool lifecycleBusy = Busy() || st == RtState::Starting || st == RtState::Stopping || exiting_;
    EnableWindow(Ctl(IDC_CORRECTION), !lifecycleBusy && st != RtState::HookLost && st != RtState::Stuck);
    EnableWindow(Ctl(IDC_KILL), !exiting_);
}

App::UiState App::ComputeUiState(const RtSnapshot& s) const {
    const COLORREF green = RGB(0x13, 0x86, 0x45), amber = RGB(0xB2, 0x6A, 0x00), red = RGB(0xC6, 0x28, 0x28),
                   grey = RGB(0x5F, 0x63, 0x68);
    if (exiting_) return {IconState::Busy, L"Exiting...", L"Unloading the runtime from DWM and waiting for its confirmation.", amber};
    if (Busy() && (lastOp_ == Op::Kill || lastOp_ == Op::Stop))
        return {IconState::Busy, L"Stopping...", L"Waiting for the runtime to confirm it has left DWM.", amber};
    switch (s.state) {
        case RtState::Starting:
            return {IconState::Busy, L"Starting...", L"Verifying and staging the runtime, then loading it into DWM. "
                                                     L"Correction starts only after the runtime confirms its hook.", amber};
        case RtState::Stopping:
            return {IconState::Busy, L"Stopping...", L"Waiting for the runtime to confirm it has left DWM.", amber};
        case RtState::Stopped:
            return {IconState::Idle, L"Off", L"The runtime is not loaded. Turn on Text correction to start it.", grey};
        case RtState::Failed:
            return {IconState::Error, L"Off - could not start", L"See the message below. Nothing is hooked.", red};
        case RtState::HookLost:
            return {IconState::Error, L"Stopped - hook lost", L"Another program replaced the DWM hook. Correction is off and "
                                                               L"is not reinstalled automatically. Use KILL to unload.", red};
        case RtState::TargetExited:
            return {IconState::Error, L"Off - DWM restarted", L"DWM exited and took the runtime with it. Turn on Text "
                                                               L"correction to start it again.", red};
        case RtState::Stuck:
            return {IconState::Error, L"Inert", L"The runtime is still loaded in DWM but does nothing; it goes away when "
                                                L"DWM restarts (sign out and back in, or restart Windows).", red};
        case RtState::Unresponsive:
            return {IconState::Error, L"Not responding", L"The runtime did not answer in time. Correction was switched to "
                                                         L"pass-through. Use KILL, or sign out if the desktop misbehaves.", red};
        case RtState::Running: break;
    }
    const ChrStatus& st = s.status;
    if (!s.flags.active) return {IconState::Idle, L"Paused", L"The runtime is loaded in DWM and passes every frame through untouched.", grey};
    if (s.flags.observeOnly)
        return {IconState::Busy, L"Observe-only", L"The hook is installed and counting presents; no pixels are written.", amber};
    if (st.lastSkipReason == CHR_SKIP_HW_PROTECTED)
        return {IconState::Active, L"Active", L"Protected (DRM) content on screen: those frames are passed through untouched.", green};
    if (st.presentsCorrected > s.correctedAtStart) {
        if (st.lastSkipReason == CHR_SKIP_NO_BACKBUFFER || st.lastSkipReason == CHR_SKIP_ENGINE)
            return {IconState::Error, L"Active - frames skipped", L"Recent frames were not corrected: " + Ascii(st.message, sizeof st.message), red};
        return {IconState::Active, L"Active", L"Correcting text in every composed frame.", green};
    }
    if (st.lastSkipReason == CHR_SKIP_NO_BACKBUFFER || st.lastSkipReason == CHR_SKIP_ENGINE)
        return {IconState::Error, L"Hooked - not correcting", L"The hook is installed but frames are skipped: " + Ascii(st.message, sizeof st.message), red};
    return {IconState::Busy, L"Hooked - waiting", L"The hook is installed. Waiting for DWM to compose the first corrected frame "
                                                  L"(move the mouse or scroll something).", amber};
}

void App::UpdateGpu(const RtSnapshot& s) {
    if (!s.haveBlock) { gpuHist_.clear(); gpuMsWindow_ = gpuMsAvg_ = -1; gpuUsLast_ = 0; return; }
    const ULONGLONG now = GetTickCount64();
    gpuHist_.push_back({now, s.status.gpuNsTotal, s.status.gpuSamples});
    while (gpuHist_.size() > 2 && now - gpuHist_.front().t > 1000) gpuHist_.pop_front();
    const GpuSample& a = gpuHist_.front();
    const GpuSample& b = gpuHist_.back();
    gpuMsWindow_ = (b.n > a.n && b.ns >= a.ns) ? (double)(b.ns - a.ns) / (double)(b.n - a.n) / 1e6 : -1;
    gpuMsAvg_ = s.status.gpuSamples ? (double)s.status.gpuNsTotal / (double)s.status.gpuSamples / 1e6 : -1;
    gpuUsLast_ = s.status.gpuUsLast;
}

std::wstring App::StatusText(const RtSnapshot& s) const {
    std::wstring o;
    wchar_t b[512];
    auto line = [&](const wchar_t* k, const std::wstring& v) {
        swprintf_s(b, L"%-17s %s\r\n", k, v.c_str());
        o += b;
    };
    line(L"Runtime", std::wstring(RtStateName(s.state)) + (s.targetPid ? L"  (dwm.exe pid " + std::to_wstring(s.targetPid) + L")" : L""));
    if (!s.error.empty()) line(L"Last problem", s.error);
    if (!hotkeyOk_) line(L"Hotkey", L"Ctrl+Alt+K unavailable (registered by another program)");
    if (!s.haveBlock) {
        o += L"\r\nThe runtime is not loaded; live counters appear once it is.\r\n";
        return o;
    }
    const ChrStatus& st = s.status;
    line(L"Hook stage", StageName(st.initStage));
    swprintf_s(b, L"%s  (stamp %08X, size %08X)", st.dwmcoreVerified ? L"verified" : L"NOT verified",
               st.dwmcoreTimeDateStamp, st.dwmcoreSizeOfImage);
    line(L"dwmcore", b);
    line(L"Hook integrity", st.hookIntact ? L"intact" : L"OVERWRITTEN by other software");
    line(L"Control tick", Num(st.controlTick) + L"  (advances every 100 ms)");
    const bool compOn = s.flags.forceComposition && !s.compSuspended && s.flags.active && !s.flags.observeOnly && st.compHook;
    line(L"Force composition", !s.flags.forceComposition ? L"off (DWM decides)" : s.compSuspended ? L"PAUSED (protected video appeared)"
                               : compOn ? L"in effect" : L"on, not in effect (needs active, not observe-only)");
    line(L"Overlay detour", Ascii(st.compMessage, sizeof st.compMessage));
    line(L"Presents", L"seen " + Num(st.presentsSeen) + L", corrected " + Num(st.presentsCorrected));
    swprintf_s(b, L"%s, %s write; %s", st.ran ? L"corrected" : L"not corrected", st.fullWrite ? L"full" : L"partial", SkipName(st.lastSkipReason));
    line(L"Last present", b);
    swprintf_s(b, L"%u from DWM, %u drawn, %lld violations", st.rects, st.writeRects, (long long)st.violations);
    line(L"Dirty rects", b);
    if (st.bbWidth) {
        swprintf_s(b, L"%u x %u, DXGI %u %s", st.bbWidth, st.bbHeight, st.bbFormat, FormatName(st.bbFormat));
        line(L"Back buffer", b);
        swprintf_s(b, L"bind 0x%X, misc 0x%X", st.bbBind, st.bbMisc);
        line(L"Buffer flags", b);
        line(L"Read path", (st.bbBind & 0x8u  ) ? L"direct (back buffer is shader-readable)"
                                                                                 : L"copied to a working texture first");
    } else {
        line(L"Back buffer", L"not reached yet");
    }
    line(L"Overlay queries", Num(st.overlaysQueries) + L", forced off " + Num(st.overlaysForcedOff));
    line(L"Protected (DRM)", Num(st.protectedPresents) + L" frames passed through");
    if (gpuMsWindow_ >= 0) swprintf_s(b, L"%.3f ms (last second), last %.3f ms", gpuMsWindow_, gpuUsLast_ / 1000.0);
    else if (gpuMsAvg_ >= 0) swprintf_s(b, L"idle, last %.3f ms", gpuUsLast_ / 1000.0);
    else swprintf_s(b, L"no samples yet");
    line(L"GPU cost", b);
    if (gpuMsAvg_ >= 0) { swprintf_s(b, L"%.3f ms over %s samples", gpuMsAvg_, Num(st.gpuSamples).c_str()); line(L"GPU cost (all)", b); }
    const uint64_t tested = st.framesReused + st.framesRecomputed;
    swprintf_s(b, L"%s reused of %s tested%s", Num(st.framesReused).c_str(), Num(tested).c_str(),
               tested ? (L"  (" + std::to_wstring((int)(100.0 * st.framesReused / tested + 0.5)) + L"%)").c_str() : L"");
    line(L"Unchanged frames", b);
    line(L"Sparse tiles", Num(st.framesSparse) + L" of " + Num(st.presentsCorrected) + L" corrected frames");
    line(L"Message", Ascii(st.message, sizeof st.message));
    line(L"Unload state", st.unloadState == CHR_UNLOAD_NONE ? L"running" : st.unloadState == CHR_UNLOAD_DRAINING ? L"draining"
                          : st.unloadState == CHR_UNLOAD_DONE ? L"done" : L"STUCK (inert)");
    line(L"Staged in", s.stagedDir);
    if (!s.dllSha256.empty()) line(L"Runtime SHA-256", s.dllSha256);
    if (!s.iniSha256.empty()) line(L"Offsets SHA-256", s.iniSha256);
    line(L"Heartbeat", Num(s.heartbeat) + L"  (presents intercepted)");
    return o;
}

void App::Refresh() {
    if (!wnd_ || !rt_) return;
    const RtSnapshot s = rt_->Snapshot();
    UpdateGpu(s);
    const UiState u = ComputeUiState(s);

    std::wstring tip = L"Chromaless - " + u.title;
    if (u.icon != trayIconState_ || tip != trayTip_) {
        trayIconState_ = u.icon;
        trayTip_ = tip;
        if (trayAdded_) {
            NOTIFYICONDATAW nd{sizeof nd};
            nd.hWnd = wnd_;
            nd.uID = 1;
            nd.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
            nd.hIcon = trayIcons_[(int)u.icon];
            wcsncpy_s(nd.szTip, tip.c_str(), _TRUNCATE);
            Shell_NotifyIconW(NIM_MODIFY, &nd);
        }
    }
    if (!IsWindowVisible(wnd_)) return;

    {
        if (titleColor_ != u.color) { titleColor_ = u.color; InvalidateRect(Ctl(IDC_STATE_TITLE), nullptr, TRUE); }
        SetText(IDC_STATE_TITLE, u.title);
        SetText(IDC_STATE_DETAIL, u.detail);
        SetText(IDC_ERROR, errorText_.empty() ? warnText_ : errorText_);
        wchar_t g[64];
        if (gpuMsWindow_ >= 0) { swprintf_s(g, L"%.2f ms", gpuMsWindow_); SetText(IDC_GPU_VALUE, g);
                                 SetText(IDC_GPU_LABEL, L"Correction GPU cost per corrected frame (average over the last second)"); }
        else if (gpuUsLast_ > 0) { swprintf_s(g, L"%.2f ms", gpuUsLast_ / 1000.0); SetText(IDC_GPU_VALUE, g);
                                   SetText(IDC_GPU_LABEL, L"Correction GPU cost per corrected frame (last measured; screen idle)"); }
        else { SetText(IDC_GPU_VALUE, L"-"); SetText(IDC_GPU_LABEL, L"Correction GPU cost per corrected frame (measured while correcting)"); }
        std::wstring prot;
        if (!s.haveBlock) prot = L"Protected video: correction pauses automatically on protected (DRM) frames.";
        else if (s.compSuspended) prot = L"Protected video appeared: force composition is paused so it can use its overlay. Re-arm when it is closed.";
        else prot = L"Protected video: none seen" + std::wstring(s.status.protectedPresents ? L" recently (" + Num(s.status.protectedPresents) + L" frames passed through)." : L".");
        SetText(IDC_PROTECTED, prot);
        EnableWindow(Ctl(IDC_REARM), s.haveBlock && s.compSuspended);
        SyncControlsFromState();
    }
    if (curTab_ == 2) {
        std::wstring t = StatusText(s);
        if (t != lastStatusText_) {
            HWND e = Ctl(IDC_STATUS_TEXT);
            DWORD a = 0, z = 0;
            SendMessageW(e, EM_GETSEL, (WPARAM)&a, (LPARAM)&z);
            const int top = (int)SendMessageW(e, EM_GETFIRSTVISIBLELINE, 0, 0);
            if (a == z) {
                SetWindowTextW(e, t.c_str());
                SendMessageW(e, EM_LINESCROLL, 0, top);
                lastStatusText_ = t;
            }
        }
    }
}

LRESULT App::PanelMessage(HWND, UINT m, WPARAM w, LPARAM l, bool* handled) {
    *handled = false;
    switch (m) {
        case WM_CTLCOLORSTATIC: case WM_CTLCOLORBTN: {
            HDC dc = (HDC)w;
            const int id = GetDlgCtrlID((HWND)l);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
            if (id == IDC_ERROR) SetTextColor(dc, RGB(0xC6, 0x28, 0x28));
            else if (id == IDC_STATE_TITLE) SetTextColor(dc, titleColor_);
            else if (id == IDC_GPU_VALUE) SetTextColor(dc, RGB(0x1D, 0x5F, 0xB8));
            else if (id == IDC_SAVE_NOTE || id == IDC_KILL_NOTE || id == IDC_GPU_LABEL || id == IDC_ADV_NOTE)
                SetTextColor(dc, RGB(0x5F, 0x63, 0x68));
            if (id == IDC_STATUS_TEXT) SetBkColor(dc, GetSysColor(COLOR_WINDOW));
            *handled = true;
            return (LRESULT)bgBrush_;
        }
        case WM_DRAWITEM: {
            auto* di = (DRAWITEMSTRUCT*)l;
            if (di->CtlID != IDC_KILL) break;
            const bool down = (di->itemState & ODS_SELECTED) != 0, dis = (di->itemState & ODS_DISABLED) != 0;
            HBRUSH br = CreateSolidBrush(dis ? RGB(0xD9, 0x9A, 0x9A) : down ? RGB(0x9E, 0x15, 0x15) : RGB(0xD3, 0x2F, 0x2F));
            HBRUSH bgb = (HBRUSH)GetStockObject(DC_BRUSH);
            SetDCBrushColor(di->hDC, GetSysColor(COLOR_WINDOW));
            FillRect(di->hDC, &di->rcItem, bgb);
            HGDIOBJ ob = SelectObject(di->hDC, br);
            HGDIOBJ op = SelectObject(di->hDC, GetStockObject(NULL_PEN));
            RoundRect(di->hDC, di->rcItem.left, di->rcItem.top, di->rcItem.right + 1, di->rcItem.bottom + 1, Dip(8), Dip(8));
            SelectObject(di->hDC, op);
            SelectObject(di->hDC, ob);
            DeleteObject(br);
            SetBkMode(di->hDC, TRANSPARENT);
            SetTextColor(di->hDC, RGB(255, 255, 255));
            HGDIOBJ of = SelectObject(di->hDC, fontTitle_);
            DrawTextW(di->hDC, L"KILL", -1, &di->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(di->hDC, of);
            if (di->itemState & ODS_FOCUS) {
                RECT f = di->rcItem; InflateRect(&f, -Dip(4), -Dip(4));
                DrawFocusRect(di->hDC, &f);
            }
            *handled = true;
            return TRUE;
        }
    }
    return 0;
}

}
