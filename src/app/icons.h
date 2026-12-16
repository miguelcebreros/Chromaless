#pragma once
#include <windows.h>

namespace chr {

enum class IconState { Idle, Busy, Active, Error };

HICON CreateStateIcon(IconState s, int size);

}
