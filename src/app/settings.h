#pragma once
#include <stdint.h>

namespace chr {

enum class StartMode : int { Tray = 0, Panel = 1 };

struct AppSettings {
    int schemaVersion = 1;

    int correction      = 1;
    int forceComposition = 1;
    int forcePartial    = 1;
    int checkRects      = 1;
    int reuseUnchanged  = 1;
    int sparseTiles     = 1;
    int ctCancel        = 1;

    bool applyOnStart   = false;
    StartMode startMode = StartMode::Tray;
    bool startWithWindows = false;
};

bool LoadSettings(AppSettings& out, const wchar_t* path = nullptr);

bool SaveSettings(const AppSettings& s, const wchar_t* path = nullptr);

bool DefaultSettingsPath(wchar_t* buf, size_t cch);

}
