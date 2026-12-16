#include "target.h"
#include "integrity.h"

#include <psapi.h>
#include <tlhelp32.h>
#include <vector>

#include "../runtime/offsets.h"

#pragma comment(lib, "psapi.lib")

namespace chr {

bool EnableDebugPrivilege() {
    HANDLE tok;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) return false;
    TOKEN_PRIVILEGES tp{};
    bool ok = LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &tp.Privileges[0].Luid) != 0;
    if (ok) {
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        ok = AdjustTokenPrivileges(tok, FALSE, &tp, sizeof tp, nullptr, nullptr) && GetLastError() == ERROR_SUCCESS;
    }
    CloseHandle(tok);
    return ok;
}

bool IsProcessElevated() {
    HANDLE tok;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    TOKEN_ELEVATION e{}; DWORD n = 0;
    bool r = GetTokenInformation(tok, TokenElevation, &e, sizeof e, &n) && e.TokenIsElevated;
    CloseHandle(tok);
    return r;
}

void TargetProcess::Close() {
    if (proc_) CloseHandle(proc_);
    proc_ = nullptr;
    pid_ = 0;
}

bool TargetProcess::OpenWithAccess(DWORD pid, std::wstring& err) {
    Close();
    const DWORD access = PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION |
                         PROCESS_CREATE_THREAD | PROCESS_DUP_HANDLE | SYNCHRONIZE;
    proc_ = OpenProcess(access, FALSE, pid);
    if (!proc_) { err = WinErr(L"OpenProcess(target)", GetLastError()); return false; }
    pid_ = pid;
    return true;
}

bool TargetProcess::OpenPid(DWORD pid, std::wstring& err) {
    if (!EnableDebugPrivilege()) { err = L"SeDebugPrivilege is unavailable: Chromaless must run as administrator"; return false; }
    return OpenWithAccess(pid, err);
}

bool TargetProcess::OpenDwm(std::wstring& err) {
    if (!EnableDebugPrivilege()) { err = L"SeDebugPrivilege is unavailable: Chromaless must run as administrator"; return false; }
    DWORD mySession = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &mySession);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) { err = WinErr(L"enumerate processes", GetLastError()); return false; }
    DWORD found = 0; int count = 0;
    PROCESSENTRY32W pe{sizeof pe};
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, L"dwm.exe") != 0) continue;
        DWORD sid = 0;
        if (ProcessIdToSessionId(pe.th32ProcessID, &sid) && sid == mySession) { found = pe.th32ProcessID; count++; }
    }
    CloseHandle(snap);
    if (!count) { err = L"no dwm.exe is running in this session"; return false; }
    if (count > 1) { err = L"more than one dwm.exe in this session; refusing to guess which one composes the desktop"; return false; }
    if (!OpenWithAccess(found, err)) return false;

    wchar_t img[MAX_PATH], want[MAX_PATH];
    DWORD n = MAX_PATH;
    if (!QueryFullProcessImageNameW(proc_, 0, img, &n)) { err = WinErr(L"query the dwm.exe image path", GetLastError()); Close(); return false; }
    UINT k = GetSystemDirectoryW(want, MAX_PATH);
    if (!k || k > MAX_PATH - 10) { err = L"system directory unavailable"; Close(); return false; }
    wcscat_s(want, L"\\dwm.exe");
    if (_wcsicmp(img, want) != 0) { err = std::wstring(L"the process named dwm.exe is not ") + want + L" (it is " + img + L")"; Close(); return false; }
    return true;
}

bool TargetProcess::Exited() const {
    return proc_ && WaitForSingleObject(proc_, 0) == WAIT_OBJECT_0;
}

bool TargetProcess::FindModule(const wchar_t* name, ModuleInfo& mi, std::wstring& err) const {
    mi = ModuleInfo{};
    if (!proc_) { err = L"no target process"; return false; }
    std::vector<HMODULE> mods(512);
    DWORD need = 0;
    for (int tries = 0; tries < 40; tries++) {
        if (!EnumProcessModulesEx(proc_, mods.data(), (DWORD)(mods.size() * sizeof(HMODULE)), &need, LIST_MODULES_64BIT)) {
            DWORD e = GetLastError();
            if (e == ERROR_PARTIAL_COPY && tries < 39) { Sleep(25); continue; }
            err = WinErr(L"enumerate the target's modules", e);
            return false;
        }
        if (need <= mods.size() * sizeof(HMODULE)) break;
        mods.resize(need / sizeof(HMODULE) + 64);
    }
    const size_t n = need / sizeof(HMODULE);
    for (size_t i = 0; i < n && i < mods.size(); i++) {
        wchar_t base[MAX_PATH];
        if (!GetModuleBaseNameW(proc_, mods[i], base, MAX_PATH)) continue;
        if (_wcsicmp(base, name) != 0) continue;
        MODULEINFO info{};
        GetModuleInformation(proc_, mods[i], &info, sizeof info);
        wchar_t full[MAX_PATH] = L"";
        GetModuleFileNameExW(proc_, mods[i], full, MAX_PATH);
        mi.present = true;
        mi.base = (uint8_t*)info.lpBaseOfDll;
        mi.size = info.SizeOfImage;
        mi.path = full;
        return true;
    }
    return true;
}

bool TargetProcess::VerifyOffsetsAgainstTarget(const wchar_t* iniPath, std::wstring& err) const {
    Offsets o;
    char e8[256];
    if (!Loader::LoadIni(iniPath, o, e8, sizeof e8)) {
        wchar_t w[256]; MultiByteToWideChar(CP_ACP, 0, e8, -1, w, 256);
        err = std::wstring(L"offsets file rejected: ") + w;
        return false;
    }
    ModuleInfo core;
    if (!FindModule(L"dwmcore.dll", core, err)) return false;
    if (!core.present) { err = L"dwmcore.dll is not loaded in the target process"; return false; }

    uint8_t hdr[0x1000];
    SIZE_T got = 0;
    if (!ReadProcessMemory(proc_, core.base, hdr, sizeof hdr, &got) || got != sizeof hdr) {
        err = WinErr(L"read dwmcore's PE header", GetLastError());
        return false;
    }
    auto* dos = (IMAGE_DOS_HEADER*)hdr;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew > (LONG)(sizeof hdr - sizeof(IMAGE_NT_HEADERS64))) {
        err = L"dwmcore in the target has no valid MZ header";
        return false;
    }
    auto* nt = (IMAGE_NT_HEADERS64*)(hdr + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) { err = L"dwmcore in the target has no PE header"; return false; }
    const uint32_t ts = nt->FileHeader.TimeDateStamp, si = nt->OptionalHeader.SizeOfImage;
    if (ts != o.timeDateStamp || si != o.sizeOfImage) {
        wchar_t b[256];
        swprintf_s(b, L"the offsets file is for a different dwmcore.dll (running %08X/%08X, file %08X/%08X). "
                      L"Windows was probably updated: regenerate dwm_offsets.ini with tools\\dwm_symbols.py, or restart "
                      L"if an update is pending.", ts, si, o.timeDateStamp, o.sizeOfImage);
        err = b;
        return false;
    }
    if ((uint64_t)o.rvaPresent + kPrologueLen > si) { err = L"offsets file: Present RVA is outside dwmcore"; return false; }
    uint8_t pro[kPrologueLen];
    if (!ReadProcessMemory(proc_, core.base + o.rvaPresent, pro, sizeof pro, &got) || got != sizeof pro) {
        err = WinErr(L"read the COverlayContext::Present prologue", GetLastError());
        return false;
    }
    if (memcmp(pro, o.prologue, kPrologueLen) != 0) {
        err = L"COverlayContext::Present in the running dwmcore differs from the offsets file (already patched by "
              L"other software, or wrong offsets)";
        return false;
    }
    return true;
}

uint64_t TargetProcess::DuplicateSelfInto(std::wstring& err) const {
    HANDLE remote = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), proc_, &remote, SYNCHRONIZE, FALSE, 0)) {
        err = WinErr(L"duplicate the host handle into the target", GetLastError());
        return 0;
    }
    return (uint64_t)(uintptr_t)remote;
}

void TargetProcess::CloseRemoteHandle(uint64_t value) const {
    if (!proc_ || !value) return;
    HANDLE dummy = nullptr;
    if (DuplicateHandle(proc_, (HANDLE)(uintptr_t)value, GetCurrentProcess(), &dummy, 0, FALSE,
                        DUPLICATE_CLOSE_SOURCE | DUPLICATE_SAME_ACCESS) && dummy)
        CloseHandle(dummy);
}

bool TargetProcess::LoadLibraryRemote(const std::wstring& dllPath, DWORD timeoutMs, std::wstring& err) const {
    auto loadLib = (LPTHREAD_START_ROUTINE)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
    if (!loadLib) { err = L"LoadLibraryW not found"; return false; }
    const SIZE_T bytes = (dllPath.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(proc_, nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!remote) { err = WinErr(L"allocate the path in the target", GetLastError()); return false; }
    if (!WriteProcessMemory(proc_, remote, dllPath.c_str(), bytes, nullptr)) {
        err = WinErr(L"write the path into the target", GetLastError());
        VirtualFreeEx(proc_, remote, 0, MEM_RELEASE);
        return false;
    }
    HANDLE t = CreateRemoteThread(proc_, nullptr, 0, loadLib, remote, 0, nullptr);
    if (!t) {
        err = WinErr(L"start the loader thread in the target", GetLastError());
        VirtualFreeEx(proc_, remote, 0, MEM_RELEASE);
        return false;
    }
    const DWORD w = WaitForSingleObject(t, timeoutMs);
    CloseHandle(t);
    if (w != WAIT_OBJECT_0) {
        err = L"the target did not finish loading the runtime in time";
        return false;
    }
    VirtualFreeEx(proc_, remote, 0, MEM_RELEASE);
    ModuleInfo mi;
    std::wstring e2;
    const wchar_t* base = wcsrchr(dllPath.c_str(), L'\\');
    if (!FindModule(base ? base + 1 : dllPath.c_str(), mi, e2)) { err = e2; return false; }
    if (!mi.present) {
        err = L"the runtime is not loaded in the target after LoadLibraryW";
        return false;
    }
    if (_wcsicmp(mi.path.c_str(), dllPath.c_str()) != 0) {
        err = L"a different Chromaless.dll is loaded in the target: " + mi.path;
        return false;
    }
    return true;
}

}
