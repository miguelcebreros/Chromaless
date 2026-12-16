#include "settings.h"

#define NOMINMAX
#include <windows.h>
#include <shlobj.h>
#include <stdio.h>
#include <string>

namespace chr {
namespace {

const wchar_t kSection[] = L"chromaless";

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring r;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) r = p;
    if (p) CoTaskMemFree(p);
    return r;
}

void EnsureParentDir(const std::wstring& file) {
    size_t slash = file.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return;
    std::wstring dir = file.substr(0, slash);
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
}

int GetInt(const wchar_t* path, const wchar_t* key, int def) {
    return (int)GetPrivateProfileIntW(kSection, key, def, path);
}
void PutInt(std::wstring& buf, const wchar_t* key, int v) {
    wchar_t line[64];
    _snwprintf_s(line, _countof(line), _TRUNCATE, L"%s=%d\r\n", key, v);
    buf += line;
}

}

bool DefaultSettingsPath(wchar_t* buf, size_t cch) {
    std::wstring appdata = KnownFolder(FOLDERID_RoamingAppData);
    if (appdata.empty()) return false;
    std::wstring p = appdata + L"\\Chromaless\\settings.ini";
    if (p.size() + 1 > cch) return false;
    wcscpy_s(buf, cch, p.c_str());
    return true;
}

bool LoadSettings(AppSettings& out, const wchar_t* path) {
    wchar_t def[MAX_PATH];
    if (!path) { if (!DefaultSettingsPath(def, MAX_PATH)) return false; path = def; }

    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        out = AppSettings{};
        return true;
    }

    AppSettings s{};
    s.schemaVersion   = GetInt(path, L"SchemaVersion", s.schemaVersion);
    auto bit = [&](const wchar_t* k, int def) { return GetInt(path, k, def) ? 1 : 0; };
    s.correction       = bit(L"Correction", s.correction);
    s.forceComposition = bit(L"ForceComposition", s.forceComposition);
    s.forcePartial     = bit(L"ForcePartial", s.forcePartial);
    s.checkRects       = bit(L"CheckRects", s.checkRects);
    s.reuseUnchanged   = bit(L"ReuseUnchanged", s.reuseUnchanged);
    s.sparseTiles      = bit(L"SparseTiles", s.sparseTiles);
    s.ctCancel         = bit(L"ClearTypeCancel", s.ctCancel);
    s.applyOnStart     = GetInt(path, L"ApplyOnStart", s.applyOnStart ? 1 : 0) != 0;
    int sm             = GetInt(path, L"StartMode", (int)s.startMode);
    s.startMode        = (sm == (int)StartMode::Panel) ? StartMode::Panel : StartMode::Tray;
    s.startWithWindows = GetInt(path, L"StartWithWindows", s.startWithWindows ? 1 : 0) != 0;
    out = s;
    return true;
}

bool SaveSettings(const AppSettings& s, const wchar_t* path) {
    wchar_t def[MAX_PATH];
    if (!path) { if (!DefaultSettingsPath(def, MAX_PATH)) return false; path = def; }
    std::wstring target = path;
    EnsureParentDir(target);

    std::wstring body;
    body += L"[";  body += kSection; body += L"]\r\n";
    body += L"; Chromaless settings. Keys are stable; edit through the app rather than by hand.\r\n";
    PutInt(body, L"SchemaVersion", s.schemaVersion);
    PutInt(body, L"Correction", s.correction ? 1 : 0);
    PutInt(body, L"ForceComposition", s.forceComposition ? 1 : 0);
    PutInt(body, L"ForcePartial", s.forcePartial ? 1 : 0);
    PutInt(body, L"CheckRects", s.checkRects ? 1 : 0);
    PutInt(body, L"ReuseUnchanged", s.reuseUnchanged ? 1 : 0);
    PutInt(body, L"SparseTiles", s.sparseTiles ? 1 : 0);
    PutInt(body, L"ClearTypeCancel", s.ctCancel ? 1 : 0);
    PutInt(body, L"ApplyOnStart", s.applyOnStart ? 1 : 0);
    PutInt(body, L"StartMode", (int)s.startMode);
    PutInt(body, L"StartWithWindows", s.startWithWindows ? 1 : 0);

    std::wstring tmp = target + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    const uint16_t bom = 0xFEFF;
    DWORD wr = 0;
    ok = ok && WriteFile(h, &bom, sizeof bom, &wr, nullptr) && wr == sizeof bom;
    const DWORD bytes = (DWORD)(body.size() * sizeof(wchar_t));
    ok = ok && WriteFile(h, body.data(), bytes, &wr, nullptr) && wr == bytes;
    ok = ok && FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp.c_str()); return false; }

    if (GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES)
        ok = MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    else
        ok = ReplaceFileW(target.c_str(), tmp.c_str(), nullptr, REPLACEFILE_WRITE_THROUGH, nullptr, nullptr) != 0;
    if (!ok) DeleteFileW(tmp.c_str());
    return ok;
}

}
