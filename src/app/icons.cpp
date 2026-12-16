#include "icons.h"

#include <math.h>
#include <stdint.h>

namespace chr {

namespace {
COLORREF StateColor(IconState s) {
    switch (s) {
        case IconState::Active: return RGB(0x1F, 0xA8, 0x5A);
        case IconState::Busy:   return RGB(0xE0, 0x9A, 0x1A);
        case IconState::Error:  return RGB(0xD3, 0x2F, 0x2F);
        default:                return RGB(0x80, 0x86, 0x8E);
    }
}
}

HICON CreateStateIcon(IconState s, int n) {
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof bi;
    bi.bV5Width = n;
    bi.bV5Height = -n;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000; bi.bV5GreenMask = 0x0000FF00; bi.bV5BlueMask = 0x000000FF; bi.bV5AlphaMask = 0xFF000000;
    void* bits = nullptr;
    HDC dc = GetDC(nullptr);
    HBITMAP color = CreateDIBSection(dc, (BITMAPINFO*)&bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, dc);
    if (!color) return nullptr;

    const COLORREF c = StateColor(s);
    const double R = n / 2.0;
    auto* px = (uint32_t*)bits;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            double r = 0, g = 0, b = 0, a = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    const double fx = x + (sx + 0.5) / 4 - R, fy = y + (sy + 0.5) / 4 - R;
                    const double d = sqrt(fx * fx + fy * fy);
                    if (d > R * 0.96) continue;
                    const double ang = atan2(-fy, fx) * 57.29577951308232;
                    const bool ring = d >= R * 0.34 && d <= R * 0.62 && !(ang >= -38 && ang <= 38);
                    r += ring ? 255 : GetRValue(c); g += ring ? 255 : GetGValue(c); b += ring ? 255 : GetBValue(c);
                    a += 1;
                }
            uint32_t v = 0;
            if (a > 0) {
                const double al = a / 16.0;
                const uint32_t A = (uint32_t)(al * 255 + 0.5);
                const uint32_t Rr = (uint32_t)(r / a * al + 0.5), Gg = (uint32_t)(g / a * al + 0.5), Bb = (uint32_t)(b / a * al + 0.5);
                v = (A << 24) | (Rr << 16) | (Gg << 8) | Bb;
            }
            px[y * n + x] = v;
        }

    static uint8_t zeros[((256 + 15) / 16) * 2 * 256];
    if (n > 256) { DeleteObject(color); return nullptr; }
    HBITMAP mask = CreateBitmap(n, n, 1, 1, zeros);
    ICONINFO ii{TRUE, 0, 0, mask, color};
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(mask);
    DeleteObject(color);
    return icon;
}

}
