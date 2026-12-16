#pragma once
#include "../engine/inplace.h"

namespace chr {

inline inplace::Settings MakeEngineSettings(int ctCancel) {
    inplace::Settings s;
    for (int i = 0; i < 3; i++) { s.off[i][0] = 0.0f; s.off[i][1] = 0.0f; }
    s.woled = 1;
    s.overlayTest = 0;
    s.bgr = false;
    s.ctCancel = ctCancel ? 1 : 0;
    return s;
}

}
