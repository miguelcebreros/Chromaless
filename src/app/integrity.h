#pragma once
#include <windows.h>
#include <string>

namespace chr {

bool Sha256Hex(const void* data, size_t len, std::wstring& hex);
bool Sha256HandleHex(HANDLE file, std::wstring& hex);
bool Sha256FileHex(const wchar_t* path, std::wstring& hex);

bool ProcessUserSid(HANDLE process, std::wstring& sid, std::wstring& err);

struct StagedRuntime {
    std::wstring dir;
    std::wstring dllPath;
    std::wstring iniPath;
    std::wstring dllSha256;
    std::wstring iniSha256;
    HANDLE dllLock = INVALID_HANDLE_VALUE;
    HANDLE iniLock = INVALID_HANDLE_VALUE;
    void ReleaseLocks();
    ~StagedRuntime() { ReleaseLocks(); }
};

struct StageRequest {
    std::wstring sourceDll;
    std::wstring sourceIni;
    std::wstring expectedDllSha256;
    std::wstring readerSid;
    std::wstring rootOverride;
};

bool StageRuntime(const StageRequest& req, StagedRuntime& out, std::wstring& err);

bool DefaultStagingDir(std::wstring& dir);

bool CheckStagedSecurity(const wchar_t* path, const std::wstring& readerSid, std::wstring& err);

std::wstring WinErr(const wchar_t* step, DWORD code);

}
