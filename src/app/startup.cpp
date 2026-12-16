#include "startup.h"

#define NOMINMAX
#define SECURITY_WIN32
#include <windows.h>
#include <taskschd.h>
#include <comdef.h>
#include <security.h>
#include <secext.h>
#include <stdio.h>
#include <string>

#pragma comment(lib, "taskschd.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "secur32.lib")

namespace chr {
namespace {

const wchar_t kTaskName[] = L"Chromaless";

void SetErr(wchar_t* err, size_t cch, const wchar_t* msg) { if (err && cch) wcsncpy_s(err, cch, msg, _TRUNCATE); }

std::wstring ExePath() {
    wchar_t p[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, p, MAX_PATH);
    return (n > 0 && n < MAX_PATH) ? std::wstring(p) : std::wstring();
}

std::wstring CurrentUser() {
    wchar_t dom[256], usr[256]; DWORD dn = 256, un = 256;
    wchar_t full[600]; DWORD fn = 600;
    if (GetUserNameExW(NameSamCompatible, full, &fn)) return full;
    if (GetComputerNameW(dom, &dn) && GetUserNameW(usr, &un)) return std::wstring(dom) + L"\\" + usr;
    return L"";
}

struct ComInit {
    HRESULT hr;
    ComInit() { hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED); }
    ~ComInit() { if (SUCCEEDED(hr)) CoUninitialize(); }
};

ITaskFolder* RootFolder(ITaskService* svc) {
    ITaskFolder* root = nullptr;
    _variant_t empty;
    svc->GetFolder(_bstr_t(L"\\"), &root);
    return root;
}

}

StartupState QueryStartupTask() {
    ComInit com;
    ITaskService* svc = nullptr;
    if (FAILED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_ITaskService, (void**)&svc)))
        return StartupState::Absent;
    StartupState result = StartupState::Absent;
    _variant_t v;
    if (SUCCEEDED(svc->Connect(v, v, v, v))) {
        if (ITaskFolder* root = RootFolder(svc)) {
            IRegisteredTask* task = nullptr;
            if (SUCCEEDED(root->GetTask(_bstr_t(kTaskName), &task)) && task) {
                result = StartupState::Mismatch;
                ITaskDefinition* def = nullptr;
                if (SUCCEEDED(task->get_Definition(&def)) && def) {
                    IActionCollection* acts = nullptr;
                    if (SUCCEEDED(def->get_Actions(&acts)) && acts) {
                        IAction* a = nullptr;
                        if (SUCCEEDED(acts->get_Item(1, &a)) && a) {
                            IExecAction* ea = nullptr;
                            if (SUCCEEDED(a->QueryInterface(IID_IExecAction, (void**)&ea)) && ea) {
                                BSTR path = nullptr;
                                if (SUCCEEDED(ea->get_Path(&path)) && path) {
                                    std::wstring want = ExePath();
                                    if (_wcsicmp(path, want.c_str()) == 0) result = StartupState::Present;
                                    SysFreeString(path);
                                }
                                ea->Release();
                            }
                            a->Release();
                        }
                        acts->Release();
                    }
                    def->Release();
                }
                task->Release();
            }
            root->Release();
        }
    }
    svc->Release();
    return result;
}

bool EnableStartupTask(wchar_t* err, size_t errCch) {
    std::wstring exe = ExePath();
    std::wstring user = CurrentUser();
    if (exe.empty() || user.empty()) { SetErr(err, errCch, L"could not determine the program path or user"); return false; }

    ComInit com;
    ITaskService* svc = nullptr;
    if (FAILED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_ITaskService, (void**)&svc))) {
        SetErr(err, errCch, L"Task Scheduler is unavailable"); return false;
    }
    bool ok = false;
    _variant_t v;
    ITaskFolder* root = nullptr;
    ITaskDefinition* def = nullptr;
    if (SUCCEEDED(svc->Connect(v, v, v, v)) && (root = RootFolder(svc)) &&
        SUCCEEDED(svc->NewTask(0, &def)) && def) {

        if (IRegistrationInfo* ri = nullptr; SUCCEEDED(def->get_RegistrationInfo(&ri)) && ri) {
            ri->put_Author(_bstr_t(L"Chromaless"));
            ri->put_Description(_bstr_t(L"Starts Chromaless at logon."));
            ri->Release();
        }
        if (IPrincipal* pr = nullptr; SUCCEEDED(def->get_Principal(&pr)) && pr) {
            pr->put_Id(_bstr_t(L"Author"));
            pr->put_UserId(_bstr_t(user.c_str()));
            pr->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN);
            pr->put_RunLevel(TASK_RUNLEVEL_HIGHEST);
            pr->Release();
        }
        if (ITaskSettings* ts = nullptr; SUCCEEDED(def->get_Settings(&ts)) && ts) {
            ts->put_DisallowStartIfOnBatteries(VARIANT_FALSE);
            ts->put_StopIfGoingOnBatteries(VARIANT_FALSE);
            ts->put_ExecutionTimeLimit(_bstr_t(L"PT0S"));
            ts->put_StartWhenAvailable(VARIANT_FALSE);
            ts->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW);
            ts->put_AllowDemandStart(VARIANT_TRUE);
            ts->put_Priority(4);
            ts->Release();
        }
        if (ITriggerCollection* tc = nullptr; SUCCEEDED(def->get_Triggers(&tc)) && tc) {
            ITrigger* trig = nullptr;
            if (SUCCEEDED(tc->Create(TASK_TRIGGER_LOGON, &trig)) && trig) {
                ILogonTrigger* lt = nullptr;
                if (SUCCEEDED(trig->QueryInterface(IID_ILogonTrigger, (void**)&lt)) && lt) {
                    lt->put_Id(_bstr_t(L"LogonTrigger"));
                    lt->put_UserId(_bstr_t(user.c_str()));
                    lt->Release();
                }
                trig->Release();
            }
            tc->Release();
        }
        if (IActionCollection* ac = nullptr; SUCCEEDED(def->get_Actions(&ac)) && ac) {
            IAction* a = nullptr;
            if (SUCCEEDED(ac->Create(TASK_ACTION_EXEC, &a)) && a) {
                IExecAction* ea = nullptr;
                if (SUCCEEDED(a->QueryInterface(IID_IExecAction, (void**)&ea)) && ea) {
                    ea->put_Path(_bstr_t(exe.c_str()));
                    std::wstring dir = exe.substr(0, exe.find_last_of(L"\\/"));
                    ea->put_WorkingDirectory(_bstr_t(dir.c_str()));
                    ea->Release();
                }
                a->Release();
            }
            ac->Release();
        }

        IRegisteredTask* reg = nullptr;
        HRESULT hr = root->RegisterTaskDefinition(
            _bstr_t(kTaskName), def, TASK_CREATE_OR_UPDATE, _variant_t(user.c_str()), v,
            TASK_LOGON_INTERACTIVE_TOKEN, _variant_t(L""), &reg);
        if (SUCCEEDED(hr) && reg) { ok = true; reg->Release(); }
        else SetErr(err, errCch, L"could not register the logon task (administrator rights required)");
    } else {
        SetErr(err, errCch, L"could not connect to Task Scheduler");
    }
    if (def) def->Release();
    if (root) root->Release();
    svc->Release();
    return ok;
}

bool DisableStartupTask(wchar_t* err, size_t errCch) {
    ComInit com;
    ITaskService* svc = nullptr;
    if (FAILED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_ITaskService, (void**)&svc))) {
        SetErr(err, errCch, L"Task Scheduler is unavailable"); return false;
    }
    bool ok = false;
    _variant_t v;
    if (SUCCEEDED(svc->Connect(v, v, v, v))) {
        if (ITaskFolder* root = RootFolder(svc)) {
            HRESULT hr = root->DeleteTask(_bstr_t(kTaskName), 0);
            ok = SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
            if (!ok) SetErr(err, errCch, L"could not remove the logon task");
            root->Release();
        }
    }
    svc->Release();
    return ok;
}

}
