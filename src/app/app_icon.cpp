#include "app_icon.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "common/canvas.h"
#include "ui/theme.h"

namespace wp {

namespace {

HICON ToIcon(const Canvas& c, int size) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP color = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    memcpy(bits, const_cast<Canvas&>(c).pixels(), (size_t)size * size * 4);
    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO ii{TRUE, 0, 0, mask, color};
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(color);
    DeleteObject(mask);
    return icon;
}

}  // namespace

// The product family's mark: a flat accent tile (the KVM app's accent square) with a stack of cards,
// the piles, on it. Flat: no gradients, no materials.
void DrawMark(Canvas& c, int x, int y, int s) {
    float k = s / 64.0f;
    auto X = [&](float u) { return x + (LONG)std::lround(u * k); };
    auto Y = [&](float u) { return y + (LONG)std::lround(u * k); };
    auto R = [&](float u) { return std::max(1, (int)std::lround(u * k)); };
    c.FillRoundRect({X(2), Y(2), X(62), Y(62)}, R(14), theme::kBrand);
    if (s <= 32) {  // tray and small icons: two cards
        c.FillRoundRect({X(13), Y(14), X(41), Y(38)}, R(5), RGB(255, 255, 255), 130);
        c.FillRoundRect({X(23), Y(26), X(51), Y(50)}, R(5), RGB(255, 255, 255));
        return;
    }
    c.FillRoundRect({X(13), Y(13), X(39), Y(35)}, R(4), RGB(255, 255, 255), 90);
    c.FillRoundRect({X(19), Y(20), X(45), Y(42)}, R(4), RGB(255, 255, 255), 160);
    c.FillRoundRect({X(25), Y(27), X(51), Y(49)}, R(4), RGB(255, 255, 255));
}

HICON MakeAppIcon(int size) {
    Canvas c(size, size);
    DrawMark(c, 0, 0, size);
    return ToIcon(c, size);
}

}  // namespace wp
