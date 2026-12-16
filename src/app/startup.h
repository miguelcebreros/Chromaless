#pragma once

namespace chr {

enum class StartupState { Absent, Present, Mismatch };

StartupState QueryStartupTask();

bool EnableStartupTask(wchar_t* err = nullptr, size_t errCch = 0);

bool DisableStartupTask(wchar_t* err = nullptr, size_t errCch = 0);

}
