// Design tokens: the same system as the KVM app of this product family (KVM-software, ui/tokens.css and
// docs/design-system.md). Quiet screens: grays plus one accent, used for the main action and "current". Pile
// colors are the user's own and only mark a pile (a dot, a thin band); they never fill a surface.
// Rules for Sideck: docs/design-system.md. Don't write color values in code; add a token here.
#pragma once

#include <windows.h>

namespace wp::theme {

// Colors follow Windows' app mode (light or dark), as the KVM app follows the OS: ApplyTheme sets them all,
// at start and when the setting changes. Read them when drawing; don't keep copies.
// Neutrals, lowest to highest: bg < surface < hover < active.
inline COLORREF kBg = RGB(0xfb, 0xfb, 0xfc);             // --bg: window background, sidebars
inline COLORREF kBackground = RGB(0xff, 0xff, 0xff);     // --surface: panels, cards
inline COLORREF kMuted = RGB(0xf3, 0xf4, 0xf6);          // --surface-hover
inline COLORREF kHover = kMuted;
inline COLORREF kActive = RGB(0xeb, 0xec, 0xf0);         // --surface-active: the current item
inline COLORREF kBorder = RGB(0xe4, 0xe5, 0xea);         // --border
inline COLORREF kBorderStrong = RGB(0xcf, 0xd1, 0xd9);   // --border-strong: inputs, buttons
inline COLORREF kForeground = RGB(0x17, 0x18, 0x1c);     // --text
inline COLORREF kSubtleFg = RGB(0x5b, 0x5e, 0x6b);       // --text-secondary
inline COLORREF kMutedFg = RGB(0x8b, 0x8e, 0x9b);        // --text-tertiary

// The accent: one per screen (its main action) and "the pile being worked on".
inline COLORREF kPrimary = RGB(0x4c, 0x5f, 0xd5);        // --accent
inline COLORREF kPrimaryHover = RGB(0x3f, 0x51, 0xc4);   // --accent-hover
inline COLORREF kPrimaryFg = RGB(0xff, 0xff, 0xff);      // --on-accent
inline COLORREF kPrimarySoft = RGB(0xec, 0xee, 0xfb);    // --accent-soft
inline COLORREF kPrimarySubtleFg = RGB(0xd6, 0xdb, 0xf7);  // secondary text on the accent
inline COLORREF kRing = kPrimary;                        // focus ring

// Status: only for states and errors.
inline COLORREF kOk = RGB(0x1f, 0x9d, 0x55);
inline COLORREF kWarn = RGB(0xc9, 0x8a, 0x04);
inline COLORREF kDanger = RGB(0xd6, 0x45, 0x3d);
inline COLORREF kOkSoft = RGB(0xe6, 0xf5, 0xec);
inline COLORREF kWarnSoft = RGB(0xfb, 0xf2, 0xdc);
inline COLORREF kDangerSoft = RGB(0xfb, 0xe9, 0xe8);

// Shadows (--shadow-pop): a cool ink in light, black and stronger in dark. Give Shade() the light alpha.
inline COLORREF kShadow = RGB(0x0f, 0x11, 0x1a);
inline double kShadowGain = 1.0;
inline BYTE Shade(int lightAlpha) { return (BYTE)(lightAlpha * kShadowGain > 255 ? 255 : lightAlpha * kShadowGain); }

// Fixed in both themes: the product mark (the app icon is baked at build time) and ink on pile colors.
constexpr COLORREF kBrand = RGB(0x4c, 0x5f, 0xd5);
constexpr COLORREF kInk = RGB(0x17, 0x18, 0x1c);

bool IsDark();
bool SystemPrefersDark();  // Settings > Personalization > Colors > app mode
bool ApplyTheme(bool dark);  // true when it changed

// Type: 11 / 12 / 13 (body) / 15 / 20 / 28 px, nothing else.
constexpr int kTextXs = 11, kTextSm = 12, kTextMd = 13, kTextLg = 15, kTextXl = 20, kText2xl = 28;

// Corner radii (DIP): chips and keycaps / buttons and inputs / cards and panels.
constexpr int kRadiusSm = 4;
constexpr int kRadius = 6;
constexpr int kRadiusLg = 10;

// Spacing (DIP): 4, 8, 12, 16, 24, 32, 48. Controls are 28 high, setting rows 44.
constexpr int kControlH = 28;
constexpr int kRowH = 44;

// The UI font: Pretendard, embedded in the exe (same look everywhere); Malgun Gothic if it can't be loaded.
// Pretendard's weights are separate families to GDI, so bold text takes UiFontFaceBold at the same weight.
const wchar_t* UiFontFace();
const wchar_t* UiFontFaceBold();
inline const wchar_t* const kFont = UiFontFace();

struct Preset {
    const wchar_t* name;
    COLORREF color;
};

// Pile colors: distinct at a glance as a dot or band on white.
constexpr Preset kPresets[] = {
    {L"차콜", RGB(0x5b, 0x5e, 0x6b)}, {L"회색", RGB(0x8b, 0x8e, 0x9b)}, {L"갈색", RGB(0x9f, 0x6b, 0x53)},
    {L"주황", RGB(0xe0, 0x7a, 0x1f)}, {L"노랑", RGB(0xd4, 0xa0, 0x17)}, {L"초록", RGB(0x1f, 0x9d, 0x55)},
    {L"파랑", RGB(0x2f, 0x80, 0xed)}, {L"보라", RGB(0x8b, 0x5c, 0xf6)}, {L"분홍", RGB(0xdb, 0x4c, 0x9a)},
    {L"빨강", RGB(0xd6, 0x45, 0x3d)},
};
constexpr int kPresetCount = sizeof(kPresets) / sizeof(kPresets[0]);

// Order used for new piles, so neighbouring piles are easy to tell apart.
constexpr int kNewPileOrder[] = {6, 5, 3, 7, 9, 8, 2, 4, 0};

// Readable text color (near-black or white) on top of `bg`.
inline COLORREF ContrastText(COLORREF bg) {
    double l = 0.2126 * GetRValue(bg) + 0.7152 * GetGValue(bg) + 0.0722 * GetBValue(bg);
    return l > 160 ? kInk : RGB(255, 255, 255);
}

inline COLORREF Mix(COLORREF a, COLORREF b, double t) {  // t=0 → a, t=1 → b
    return RGB((int)(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * t),
               (int)(GetGValue(a) + (GetGValue(b) - GetGValue(a)) * t),
               (int)(GetBValue(a) + (GetBValue(b) - GetBValue(a)) * t));
}

}  // namespace wp::theme
