#pragma once
#include <algorithm>
#include <cmath>

enum Kernel { K_OLD_BILINEAR = 0, K_OLD_MITCHELL = 1, K_CATMULL = 2, K_BALANCED = 3, K_SMOOTH = 4, K_COUNT };

static inline void KernelWeights(float t, int kind, float w[4]) {
    float B = 0.0f, C = 0.5f;
    if (kind == K_BALANCED) { B = 0.2f; C = 0.6f; }
    else if (kind == K_SMOOTH) { B = 0.3f; C = 0.5f; }
    auto k = [&](float x) {
        x = fabsf(x);
        if (x < 1) return ((12 - 9 * B - 6 * C) * x * x * x + (-18 + 12 * B + 6 * C) * x * x + (6 - 2 * B)) / 6;
        if (x < 2) return ((-B - 6 * C) * x * x * x + (6 * B + 30 * C) * x * x + (-12 * B - 48 * C) * x + (8 * B + 24 * C)) / 6;
        return 0.0f;
    };
    w[0] = k(t + 1); w[1] = k(t); w[2] = k(1 - t); w[3] = k(2 - t);
    float s = w[0] + w[1] + w[2] + w[3];
    for (int i = 0; i < 4; i++) w[i] /= s;
}

static inline void ChannelTaps(float d, int kind, int& base, float w[4]) {
    if (d < -2) d = -2;
    if (d > 2) d = 2;
    float fl = floorf(d);
    base = (int)fl - 1;
    KernelWeights(d - fl, kind, w);
}
