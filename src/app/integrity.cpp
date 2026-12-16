#include "integrity.h"

#include <aclapi.h>
#include <bcrypt.h>
#include <sddl.h>
#include <shlobj.h>
#include <vector>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "advapi32.lib")

namespace chr {

std::wstring WinErr(const wchar_t* step, DWORD code) {
    wchar_t* msg = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                   code, 0, (LPWSTR)&msg, 0, nullptr);
    std::wstring m = msg ? msg : L"";
    if (msg) LocalFree(msg);
    while (!m.empty() && (m.back() == L'\r' || m.back() == L'\n' || m.back() == L' ' || m.back() == L'.')) m.pop_back();
    wchar_t head[64];
    swprintf_s(head, L" failed (Win32 %lu", code);
    return std::wstring(step) + head + (m.empty() ? L")" : L": " + m + L")");
}

namespace {

struct Hasher {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    bool ok = false;
    Hasher() {
        ok = BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) &&
             BCRYPT_SUCCESS(BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0));
    }
    ~Hasher() {
        if (h) BCryptDestroyHash(h);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    }
    bool Update(const void* p, ULONG n) { return ok && BCRYPT_SUCCESS(BCryptHashData(h, (PUCHAR)p, n, 0)); }
    bool Final(std::wstring& hex) {
        UCHAR d[32];
        if (!ok || !BCRYPT_SUCCESS(BCryptFinishHash(h, d, sizeof d, 0))) return false;
        static const wchar_t* k = L"0123456789abcdef";
        hex.clear();
        for (UCHAR b : d) { hex += k[b >> 4]; hex += k[b & 15]; }
        return true;
    }
};

}

bool Sha256Hex(const void* data, size_t len, std::wstring& hex) {
    Hasher hs;
    const uint8_t* p = (const uint8_t*)data;
    while (len) {
        ULONG n = (ULONG)(len > (1u << 30) ? (1u << 30) : len);
        if (!hs.Update(p, n)) return false;
        p += n; len -= n;
    }
    return hs.Final(hex);
}

bool Sha256HandleHex(HANDLE file, std::wstring& hex) {
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(file, zero, nullptr, FILE_BEGIN)) return false;
    Hasher hs;
    std::vector<uint8_t> buf(64 * 1024);
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(file, buf.data(), (DWORD)buf.size(), &got, nullptr)) return false;
        if (!got) break;
        if (!hs.Update(buf.data(), got)) return false;
    }
    return hs.Final(hex);
}

bool Sha256FileHex(const wchar_t* path, std::wstring& hex) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = Sha256HandleHex(h, hex);
    CloseHandle(h);
    return ok;
}

bool ProcessUserSid(HANDLE process, std::wstring& sid, std::wstring& err) {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &tok)) { err = WinErr(L"OpenProcessToken(target)", GetLastError()); return false; }
    DWORD len = 0;
    GetTokenInformation(tok, TokenUser, nullptr, 0, &len);
    std::vector<uint8_t> buf(len ? len : 1);
    bool ok = false;
    if (GetTokenInformation(tok, TokenUser, buf.data(), len, &len)) {
        LPWSTR s = nullptr;
        if (ConvertSidToStringSidW(((TOKEN_USER*)buf.data())->User.Sid, &s)) { sid = s; LocalFree(s); ok = true; }
        else err = WinErr(L"ConvertSidToStringSid", GetLastError());
    } else {
        err = WinErr(L"GetTokenInformation(target, TokenUser)", GetLastError());
    }
    CloseHandle(tok);
    return ok;
}

namespace {

bool AdjustPrivilege(const wchar_t* name, bool enable, bool* wasEnabled) {
    HANDLE tok;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) return false;
    TOKEN_PRIVILEGES tp{}, prev{};
    DWORD prevLen = sizeof prev;
    bool ok = LookupPrivilegeValueW(nullptr, name, &tp.Privileges[0].Luid) != 0;
    if (ok) {
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Attributes = enable ? SE_PRIVILEGE_ENABLED : 0;
        ok = AdjustTokenPrivileges(tok, FALSE, &tp, sizeof tp, &prev, &prevLen) && GetLastError() == ERROR_SUCCESS;
        if (ok && wasEnabled) *wasEnabled = prev.PrivilegeCount == 0 || (prev.Privileges[0].Attributes & SE_PRIVILEGE_ENABLED);
    }
    CloseHandle(tok);
    return ok;
}

struct ScopedPrivilege {
    const wchar_t* name; bool was = true, ok = false;
    explicit ScopedPrivilege(const wchar_t* n) : name(n) { ok = AdjustPrivilege(n, true, &was); }
    ~ScopedPrivilege() { if (ok && !was) AdjustPrivilege(name, false, nullptr); }
};

struct LocalSd {
    PSECURITY_DESCRIPTOR p = nullptr;
    ~LocalSd() { if (p) LocalFree(p); }
};

bool MakeStageSd(const std::wstring& readerSid, LocalSd& sd, std::wstring& err) {
    std::wstring sddl = L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FRFX;;;" + readerSid + L")";
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd.p, nullptr)) {
        err = WinErr(L"build the staging ACL", GetLastError());
        return false;
    }
    return true;
}

bool SidEq(PSID a, WELL_KNOWN_SID_TYPE t) {
    BYTE buf[SECURITY_MAX_SID_SIZE]; DWORD n = sizeof buf;
    return CreateWellKnownSid(t, nullptr, buf, &n) && EqualSid(a, buf);
}

bool ReadWholeFile(const std::wstring& path, size_t cap, std::vector<uint8_t>& out, std::wstring& err) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { err = WinErr((L"open " + path).c_str(), GetLastError()); return false; }
    LARGE_INTEGER sz{};
    bool ok = GetFileSizeEx(h, &sz) != 0;
    if (!ok) err = WinErr((L"size of " + path).c_str(), GetLastError());
    else if (sz.QuadPart <= 0 || (uint64_t)sz.QuadPart > cap) { err = path + L" has an unexpected size"; ok = false; }
    if (ok) {
        out.resize((size_t)sz.QuadPart);
        DWORD got = 0;
        ok = ReadFile(h, out.data(), (DWORD)out.size(), &got, nullptr) && got == out.size();
        if (!ok) err = WinErr((L"read " + path).c_str(), GetLastError());
    }
    CloseHandle(h);
    return ok;
}

bool SecureDirectory(const std::wstring& dir, const std::wstring& readerSid, std::wstring& err) {
    LocalSd sd;
    if (!MakeStageSd(readerSid, sd, err)) return false;
    SECURITY_ATTRIBUTES sa{sizeof sa, sd.p, FALSE};
    if (!CreateDirectoryW(dir.c_str(), &sa) && GetLastError() != ERROR_ALREADY_EXISTS) {
        err = WinErr((L"create " + dir).c_str(), GetLastError());
        return false;
    }
    const DWORD access = READ_CONTROL | WRITE_DAC | WRITE_OWNER;
    const DWORD flags = FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT;
    HANDLE h = CreateFileW(dir.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, flags, nullptr);
    if (h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED) {
        ScopedPrivilege own(SE_TAKE_OWNERSHIP_NAME), rest(SE_RESTORE_NAME);
        h = CreateFileW(dir.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_EXISTING, flags, nullptr);
    }
    if (h == INVALID_HANDLE_VALUE) { err = WinErr((L"open " + dir + L" to secure it").c_str(), GetLastError()); return false; }
    BY_HANDLE_FILE_INFORMATION fi{};
    bool ok = GetFileInformationByHandle(h, &fi) != 0;
    if (!ok) err = WinErr(L"query the staging directory", GetLastError());
    else if (fi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) { err = dir + L" is a reparse point (junction/link); refusing to stage into it"; ok = false; }
    else if (!(fi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) { err = dir + L" is not a directory"; ok = false; }
    if (ok) {
        PSID owner = nullptr; PACL dacl = nullptr; BOOL present = FALSE, def = FALSE;
        GetSecurityDescriptorOwner(sd.p, &owner, &def);
        GetSecurityDescriptorDacl(sd.p, &present, &dacl, &def);
        DWORD e = SetSecurityInfo(h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION |
                                  PROTECTED_DACL_SECURITY_INFORMATION, owner, nullptr, dacl, nullptr);
        if (e != ERROR_SUCCESS) { err = WinErr(L"apply the staging directory ACL", e); ok = false; }
    }
    CloseHandle(h);
    return ok && CheckStagedSecurity(dir.c_str(), readerSid, err);
}

bool WriteStaged(const std::wstring& final, const std::vector<uint8_t>& data, std::wstring& err) {
    std::wstring tmp = final + L".staging";
    if (!DeleteFileW(tmp.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) {
        err = WinErr((L"remove stale " + tmp).c_str(), GetLastError());
        return false;
    }
    LocalSd owner;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BA", SDDL_REVISION_1, &owner.p, nullptr)) {
        err = WinErr(L"build the staged file owner", GetLastError());
        return false;
    }
    SECURITY_ATTRIBUTES sa{sizeof sa, owner.p, FALSE};
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, &sa, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { err = WinErr((L"create " + tmp).c_str(), GetLastError()); return false; }
    DWORD wr = 0;
    bool ok = WriteFile(h, data.data(), (DWORD)data.size(), &wr, nullptr) && wr == data.size() && FlushFileBuffers(h);
    DWORD e = GetLastError();
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp.c_str()); err = WinErr((L"write " + tmp).c_str(), e); return false; }
    if (!MoveFileExW(tmp.c_str(), final.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        e = GetLastError();
        DeleteFileW(tmp.c_str());
        err = WinErr((L"replace " + final).c_str(), e);
        return false;
    }
    return true;
}

bool LockAndVerify(const std::wstring& path, const std::wstring& expected, const std::wstring& readerSid, HANDLE& lock,
                   std::wstring& hash, std::wstring& err) {
    lock = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (lock == INVALID_HANDLE_VALUE) { err = WinErr((L"open staged " + path).c_str(), GetLastError()); return false; }
    if (!Sha256HandleHex(lock, hash)) { err = WinErr((L"hash staged " + path).c_str(), GetLastError()); goto fail; }
    if (_wcsicmp(hash.c_str(), expected.c_str()) != 0) {
        err = L"SHA-256 of staged " + path + L" is " + hash + L", expected " + expected;
        goto fail;
    }
    if (!CheckStagedSecurity(path.c_str(), readerSid, err)) goto fail;
    return true;
fail:
    CloseHandle(lock);
    lock = INVALID_HANDLE_VALUE;
    return false;
}

}

void StagedRuntime::ReleaseLocks() {
    if (dllLock != INVALID_HANDLE_VALUE) { CloseHandle(dllLock); dllLock = INVALID_HANDLE_VALUE; }
    if (iniLock != INVALID_HANDLE_VALUE) { CloseHandle(iniLock); iniLock = INVALID_HANDLE_VALUE; }
}

bool DefaultStagingDir(std::wstring& dir) {
    PWSTR p = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &p)) || !p) { if (p) CoTaskMemFree(p); return false; }
    dir = std::wstring(p) + L"\\Chromaless";
    CoTaskMemFree(p);
    return true;
}

bool CheckStagedSecurity(const wchar_t* path, const std::wstring& readerSid, std::wstring& err) {
    PSID owner = nullptr; PACL dacl = nullptr; PSECURITY_DESCRIPTOR sd = nullptr;
    DWORD e = GetNamedSecurityInfoW(path, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                    &owner, nullptr, &dacl, nullptr, &sd);
    if (e != ERROR_SUCCESS) { err = WinErr((std::wstring(L"read the security of ") + path).c_str(), e); return false; }
    PSID reader = nullptr;
    ConvertStringSidToSidW(readerSid.c_str(), &reader);
    bool ok = true;
    SECURITY_DESCRIPTOR_CONTROL ctl = 0; DWORD rev = 0;
    GetSecurityDescriptorControl(sd, &ctl, &rev);
    const DWORD kWrite = FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES | FILE_DELETE_CHILD |
                         DELETE | WRITE_DAC | WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL;
    if (!reader) { err = L"invalid reader SID " + readerSid; ok = false; }
    else if (!owner || !(SidEq(owner, WinBuiltinAdministratorsSid) || SidEq(owner, WinLocalSystemSid))) {
        err = std::wstring(path) + L": owner is not Administrators/SYSTEM"; ok = false;
    } else if (!(ctl & SE_DACL_PROTECTED) && !(ctl & SE_DACL_AUTO_INHERITED && dacl)) {
        err = std::wstring(path) + L": DACL is not protected"; ok = false;
    } else if (!dacl) {
        err = std::wstring(path) + L": NULL DACL (everyone has full access)"; ok = false;
    } else {
        for (DWORD i = 0; ok && i < dacl->AceCount; i++) {
            ACE_HEADER* h = nullptr;
            if (!GetAce(dacl, i, (void**)&h)) { err = L"unreadable ACE"; ok = false; break; }
            if (h->AceType != ACCESS_ALLOWED_ACE_TYPE) continue;
            auto* a = (ACCESS_ALLOWED_ACE*)h;
            PSID s = &a->SidStart;
            if (SidEq(s, WinLocalSystemSid) || SidEq(s, WinBuiltinAdministratorsSid)) continue;
            if (EqualSid(s, reader)) {
                if (a->Mask & kWrite) { err = std::wstring(path) + L": the DWM account has write/delete/ownership rights"; ok = false; }
                continue;
            }
            LPWSTR str = nullptr; ConvertSidToStringSidW(s, &str);
            err = std::wstring(path) + L": unexpected access entry for " + (str ? str : L"?");
            if (str) LocalFree(str);
            ok = false;
        }
    }
    if (reader) LocalFree(reader);
    LocalFree(sd);
    return ok;
}

bool StageRuntime(const StageRequest& req, StagedRuntime& out, std::wstring& err) {
    out.ReleaseLocks();
    std::wstring dir = req.rootOverride;
    if (dir.empty() && !DefaultStagingDir(dir)) { err = L"%ProgramData% is unavailable"; return false; }
    if (req.readerSid.empty()) { err = L"no reader SID for the staging ACL"; return false; }

    std::vector<uint8_t> dll, ini;
    if (!ReadWholeFile(req.sourceDll, 64u << 20, dll, err)) return false;
    std::wstring dllHash, iniHash;
    if (!Sha256Hex(dll.data(), dll.size(), dllHash)) { err = L"SHA-256 unavailable (BCrypt)"; return false; }
    if (_wcsicmp(dllHash.c_str(), req.expectedDllSha256.c_str()) != 0) {
        err = req.sourceDll + L" does not match this build of Chromaless.exe (SHA-256 " + dllHash + L", expected " +
              req.expectedDllSha256 + L"). Reinstall both files together.";
        return false;
    }
    if (!ReadWholeFile(req.sourceIni, 1u << 20, ini, err)) return false;
    if (!Sha256Hex(ini.data(), ini.size(), iniHash)) { err = L"SHA-256 unavailable (BCrypt)"; return false; }

    if (!SecureDirectory(dir, req.readerSid, err)) return false;
    out.dir = dir;
    out.dllPath = dir + L"\\Chromaless.dll";
    out.iniPath = dir + L"\\dwm_offsets.ini";

    std::wstring existing, secErr;
    const bool reuse = Sha256FileHex(out.dllPath.c_str(), existing) && _wcsicmp(existing.c_str(), dllHash.c_str()) == 0 &&
                       CheckStagedSecurity(out.dllPath.c_str(), req.readerSid, secErr);
    if (!reuse && !WriteStaged(out.dllPath, dll, err)) return false;
    if (!WriteStaged(out.iniPath, ini, err)) return false;

    if (!LockAndVerify(out.dllPath, req.expectedDllSha256, req.readerSid, out.dllLock, out.dllSha256, err)) return false;
    if (!LockAndVerify(out.iniPath, iniHash, req.readerSid, out.iniLock, out.iniSha256, err)) { out.ReleaseLocks(); return false; }
    return true;
}

}
