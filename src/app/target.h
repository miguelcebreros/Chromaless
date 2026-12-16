#pragma once
#include <windows.h>
#include <stdint.h>
#include <string>

namespace chr {

struct ModuleInfo {
    bool present = false;
    uint8_t* base = nullptr;
    uint32_t size = 0;
    std::wstring path;
};

class TargetProcess {
public:
    TargetProcess() = default;
    ~TargetProcess() { Close(); }
    TargetProcess(const TargetProcess&) = delete;
    TargetProcess& operator=(const TargetProcess&) = delete;

    bool OpenDwm(std::wstring& err);
    bool OpenPid(DWORD pid, std::wstring& err);
    void Close();

    bool IsOpen() const { return proc_ != nullptr; }
    DWORD Pid() const { return pid_; }
    HANDLE Handle() const { return proc_; }
    bool Exited() const;

    bool FindModule(const wchar_t* name, ModuleInfo& mi, std::wstring& err) const;

    bool VerifyOffsetsAgainstTarget(const wchar_t* iniPath, std::wstring& err) const;

    uint64_t DuplicateSelfInto(std::wstring& err) const;
    void CloseRemoteHandle(uint64_t value) const;

    bool LoadLibraryRemote(const std::wstring& dllPath, DWORD timeoutMs, std::wstring& err) const;

private:
    HANDLE proc_ = nullptr;
    DWORD pid_ = 0;
    bool OpenWithAccess(DWORD pid, std::wstring& err);
};

bool EnableDebugPrivilege();
bool IsProcessElevated();

}
