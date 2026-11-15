#include "app_icon.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "common/canvas.h"

namespace wp {

namespace {

// A paper card in the drawer: flat color with volume — lighter top, darker bottom, a highlight on its top
// edge and a soft shadow below, so it reads as a solid block, not a line.
struct Card {
    float y, h;
    COLORREF top, bottom;
};

void DrawCards(Canvas& c, int ox, int oy, int s, const std::vector<Card>& cards, float left, float right) {
    float k = s / 64.0f;
    int px = std::max(1, (int)std::lround(k));  // ~1 grid unit, at least 1 px
    int radius = std::max(1, (int)std::lround(2 * k));
    for (const Card& card : cards) {  // bottom card first: each one's shadow falls on the one below
        RECT r{ox + (LONG)std::lround(left * k), oy + (LONG)std::lround(card.y * k), ox + (LONG)std::lround(right * k),
               oy + (LONG)std::lround((card.y + card.h) * k)};
        if (r.bottom - r.top < 2) r.bottom = r.top + 2;
        c.FillRoundRect({r.left, r.top + px, r.right, r.bottom + px}, radius, RGB(0x26, 0x16, 0x0C), 110);
        c.FillRoundRectV(r, radius, card.top, card.bottom);
        if (r.bottom - r.top >= 4)
            c.FillRoundRect({r.left + px, r.top, r.right - px, r.top + px}, radius, RGB(255, 255, 255), 150);
    }
}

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

// Card colors (top -> bottom of each card): Nocellara Green, note mint, paper.
constexpr COLORREF kGreenTop = RGB(0x86, 0xA6, 0x3E), kGreenBottom = RGB(0x5C, 0x7A, 0x20);
constexpr COLORREF kMintTop = RGB(0xD6, 0xF0, 0xE2), kMintBottom = RGB(0xA6, 0xD2, 0xBA);
constexpr COLORREF kPaperTop = RGB(0xFF, 0xFF, 0xFF), kPaperBottom = RGB(0xEC, 0xE2, 0xD4);
// Walnut, lit from above (the drawer's gradient runs over the whole tile height).
constexpr COLORREF kWalnutTop = RGB(0x9A, 0x6A, 0x44), kWalnutBottom = RGB(0x46, 0x2B, 0x1B);
constexpr COLORREF kShadow = RGB(0x26, 0x16, 0x0C);

COLORREF Lerp(COLORREF a, COLORREF b, float t) {
    auto ch = [t](int x, int y) { return (BYTE)std::lround(x + (y - x) * t); };
    return RGB(ch(GetRValue(a), GetRValue(b)), ch(GetGValue(a), GetGValue(b)), ch(GetBValue(a), GetBValue(b)));
}

}  // namespace

void DrawMark(Canvas& c, int x, int y, int s) {
    float k = s / 64.0f;
    auto X = [&](float u) { return x + (LONG)std::lround(u * k); };
    auto Y = [&](float u) { return y + (LONG)std::lround(u * k); };
    int px = std::max(1, (int)std::lround(k)), radius = (int)std::lround(14 * k);
    bool small = s <= 32;  // tray and small icons: fewer, thicker parts so they read as surfaces
    // The desktop: a paper tile with a hairline edge so it holds on light backgrounds.
    c.FillRoundRect({X(2), Y(2), X(62), Y(62)}, radius, RGB(0xB8, 0xAE, 0xA0));
    c.FillRoundRectV({X(2) + 1, Y(2) + 1, X(62) - 1, Y(62) - 1}, std::max(1, radius - 1), RGB(0xFB, 0xF8, 0xF2),
                     RGB(0xE8, 0xE0, 0xD3));
    // Sideck: the walnut drawer docked on the right edge (square on its open side), its shadow on the desktop.
    const float dl = small ? 27.0f : 29.0f;
    c.FillRoundRect({X(dl) - 2 * px, Y(2), X(dl + 16), Y(62)}, 0, kShadow, 60);
    c.FillRoundRectV({X(dl), Y(2), X(62), Y(62)}, radius, kWalnutTop, kWalnutBottom);
    c.FillRoundRectV({X(dl), Y(2), X(dl + 16), Y(62)}, 0, kWalnutTop, kWalnutBottom);
    // The bookmark handle sticking out toward the desktop, with its grip.
    const float ht = small ? 20.0f : 22.0f, hb = small ? 44.0f : 42.0f, hl = small ? 17.0f : 20.0f;
    float t0 = (ht - 2) / 60, t1 = (hb - 2) / 60;
    c.FillRoundRect({X(hl) - px, Y(ht) + px, X(dl + 2), Y(hb) + px}, (int)std::lround(4 * k), kShadow, 70);
    c.FillRoundRectV({X(hl), Y(ht), X(dl + 2), Y(hb)}, (int)std::lround(4 * k), Lerp(kWalnutTop, kWalnutBottom, t0),
                     Lerp(kWalnutTop, kWalnutBottom, t1));
    if (!small)
        for (int i = -1; i <= 1; ++i)
            c.FillRoundRect({X(hl + 2.5f), Y(32 + i * 5.0f - 0.8f), X(hl + 6.5f), Y(32 + i * 5.0f + 0.8f)}, px,
                            RGB(0xF6, 0xEE, 0xE4), 220);
    // Pile cards stacked down the drawer.
    if (small)
        DrawCards(c, x, y, s, {{12, 13, kGreenTop, kGreenBottom}, {31, 13, kPaperTop, kPaperBottom}}, dl + 5, 57);
    else
        DrawCards(c, x, y, s,
                  {{10, 10, kGreenTop, kGreenBottom}, {24, 10, kMintTop, kMintBottom}, {38, 10, kPaperTop, kPaperBottom}},
                  dl + 5, 57);
}

HICON MakeAppIcon(int size) {
    Canvas c(size, size);
    DrawMark(c, 0, 0, size);
    return ToIcon(c, size);
}

}  // namespace wp
