#include "close_confirm.h"

#include <windowsx.h>

#include <algorithm>

#include "common/canvas.h"
#include "common/win_util.h"
#include "ui/popup_base.h"
#include "ui/theme.h"

namespace wp {

namespace {

constexpr int kWidth = 360, kPad = 20, kAppRowH = 36, kMaxRows = 5, kIcon = 20;

struct ConfirmState {
    const CloseAllSpec* spec = nullptr;
    HWND hwnd = nullptr;
    UINT dpi = 96;
    SIZE size{};
    std::wstring title, text, warning;
    RECT titleRect{}, textRect{}, listRect{}, warnRect{}, warnTextRect{}, cancelRect{}, closeRect{};
    int rows = 0;          // app rows drawn (the last one may be "외 …")
    int hover = 0;         // 1 cancel, 2 close
    bool done = false, confirmed = false;
};

ConfirmState* g_cs = nullptr;

void Layout(ConfirmState& s) {
    auto S = [&](int v) { return Scale(v, s.dpi); };
    int w = S(kWidth), pad = S(kPad), inner = w - 2 * pad;
    int y = pad;
    int th = MeasureUiText(s.title, S(15), true, inner).cy;
    s.titleRect = {pad, y, w - pad, y + th};
    y += th + S(6);
    int dh = MeasureUiText(s.text, S(12), false, inner).cy;
    s.textRect = {pad, y, w - pad, y + dh};
    y += dh + S(14);
    int n = (int)s.spec->apps.size();
    s.rows = n > kMaxRows ? kMaxRows : n;
    s.listRect = {pad, y, w - pad, y + s.rows * S(kAppRowH)};
    y = s.listRect.bottom;
    if (!s.warning.empty()) {
        y += S(12);
        int wh = MeasureUiText(s.warning, S(12), false, inner - S(24) - S(18)).cy;
        s.warnRect = {pad, y, w - pad, y + wh + S(20)};
        s.warnTextRect = {pad + S(12) + S(18), y + S(10), w - pad - S(12), y + S(10) + wh};
        y = s.warnRect.bottom;
    }
    y += S(20);
    int bh = S(theme::kControlH);
    int closeW = MeasureUiText(L"모두 닫기", S(13), true).cx + S(32);
    int cancelW = MeasureUiText(L"취소", S(13), true).cx + S(32);
    s.closeRect = {w - pad - closeW, y, w - pad, y + bh};
    s.cancelRect = {s.closeRect.left - S(8) - cancelW, y, s.closeRect.left - S(8), y + bh};
    s.size = {w, s.closeRect.bottom + pad};
}

void Paint(ConfirmState& s, HDC dc) {
    using namespace theme;
    auto S = [&](int v) { return Scale(v, s.dpi); };
    Canvas c(s.size.cx, s.size.cy);
    int w = s.size.cx;
    c.FillRoundRect({0, 0, w, s.size.cy}, 0, kBackground);
    if (!HasDwmRoundedCorners()) c.StrokeRoundRect({0, 0, w, s.size.cy}, 0, 1, kBorder);
    c.Text(s.title, s.titleRect, kForeground, S(15), true, DT_LEFT | DT_TOP | DT_WORDBREAK);
    c.Text(s.text, s.textRect, kSubtleFg, S(12), false, DT_LEFT | DT_TOP | DT_WORDBREAK);

    // The apps, in one bordered group: icon, name, how many windows.
    c.FillRoundRect(s.listRect, S(kRadiusLg), kBackground);
    c.StrokeRoundRect(s.listRect, S(kRadiusLg), 1, kBorder);
    const auto& apps = s.spec->apps;
    for (int i = 0; i < s.rows; ++i) {
        RECT r{s.listRect.left, s.listRect.top + i * S(kAppRowH), s.listRect.right, s.listRect.top + (i + 1) * S(kAppRowH)};
        if (i) c.FillRoundRect({r.left + 1, r.top, r.right - 1, r.top + 1}, 0, kBorder);
        bool rest = i == kMaxRows - 1 && (int)apps.size() > kMaxRows;
        std::wstring name, count;
        int x = r.left + S(12);
        if (rest) {
            int windows = 0;
            for (size_t k = i; k < apps.size(); ++k) windows += apps[k].windows;
            name = L"외 앱 " + std::to_wstring(apps.size() - i) + L"개";
            count = L"창 " + std::to_wstring(windows) + L"개";
        } else {
            if (apps[i].icon) c.DrawIcon(apps[i].icon, x, (r.top + r.bottom - S(kIcon)) / 2, S(kIcon));
            name = apps[i].name;
            count = L"창 " + std::to_wstring(apps[i].windows) + L"개";
        }
        int nx = x + S(kIcon) + S(10);
        int cw = MeasureUiText(count, S(12), false).cx;
        c.Text(count, {r.right - S(12) - cw, r.top, r.right - S(12), r.bottom}, kMutedFg, S(12), false,
               DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        c.Text(name, {rest ? x : nx, r.top, r.right - S(12) - cw - S(8), r.bottom}, kForeground, S(13), !rest,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    if (!s.warning.empty()) {
        c.FillRoundRect(s.warnRect, S(kRadius), kWarnSoft);
        RECT icon{s.warnRect.left + S(12), s.warnTextRect.top, s.warnRect.left + S(12) + S(14), s.warnTextRect.top + S(16)};
        c.Glyph(0xE7BA, icon, kWarn, S(12));  // Warning
        c.Text(s.warning, s.warnTextRect, kForeground, S(12), false, DT_LEFT | DT_TOP | DT_WORDBREAK);
    }

    // Cancel is the safe one; closing is the destructive one, in the danger color.
    c.FillRoundRect(s.cancelRect, S(kRadius), s.hover == 1 ? kMuted : kBackground);
    c.StrokeRoundRect(s.cancelRect, S(kRadius), 1, kBorderStrong);
    c.Text(L"취소", s.cancelRect, kForeground, S(13), true, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    c.FillRoundRect(s.closeRect, S(kRadius), s.hover == 2 ? Mix(kDanger, RGB(0, 0, 0), 0.12) : kDanger);
    c.Text(L"모두 닫기", s.closeRect, RGB(255, 255, 255), S(13), true, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    c.Blit(dc);
}

LRESULT CALLBACK ConfirmProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    ConfirmState* s = g_cs;
    if (!s) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            Paint(*s, dc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_MOUSEMOVE: {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            int hv = PtInRect(&s->cancelRect, p) ? 1 : PtInRect(&s->closeRect, p) ? 2 : 0;
            if (hv != s->hover) {
                s->hover = hv;
                InvalidateRect(h, nullptr, FALSE);
            }
            SetCursor(LoadCursorW(nullptr, hv ? IDC_HAND : IDC_ARROW));
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
            TrackMouseEvent(&tme);
            return 0;
        }
        case WM_MOUSELEAVE:
            s->hover = 0;
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_LBUTTONUP: {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (PtInRect(&s->closeRect, p)) s->confirmed = s->done = true;
            else if (PtInRect(&s->cancelRect, p)) s->done = true;
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE || wp == VK_RETURN) s->done = true;
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) s->done = true;  // clicked elsewhere: nothing closes
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

bool ConfirmCloseAll(const CloseAllSpec& spec, POINT anchor) {
    if (g_cs || spec.total <= 0) return false;
    ConfirmState s;
    s.spec = &spec;
    s.dpi = DpiForPoint(anchor);
    s.title = L"창 " + std::to_wstring(spec.total) + L"개를 모두 닫을까요?";
    s.text = L"'" + spec.pileName + L"' 더미를 끝내요. 저장하지 않은 문서는 앱이 저장할지 물어봐요.";
    if (!spec.browser.empty())
        s.warning = spec.browser + L" 창은 열린 탭까지 함께 닫혀요. 다시 열려면 " + spec.browser +
                    L"에서 Ctrl+Shift+T를 누르세요.";
    Layout(s);
    auto S = [&](int v) { return Scale(v, s.dpi); };
    RECT r = ClampToWorkArea({anchor.x + S(8), anchor.y + S(8), anchor.x + S(8) + s.size.cx, anchor.y + S(8) + s.size.cy},
                             anchor);
    g_cs = &s;
    s.hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, RegisterPopupClass(L"WindowPilesCloseAll", ConfirmProc),
                             L"창 모두 닫기", WS_POPUP, r.left, r.top, s.size.cx, s.size.cy, nullptr, nullptr,
                             GetModuleHandleW(nullptr), nullptr);
    ApplyRoundedCorners(s.hwnd);
    ShowWindow(s.hwnd, SW_SHOW);
    SetForegroundWindow(s.hwnd);
    SetFocus(s.hwnd);

    MSG msg;
    while (!s.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_QUIT) {
            PostQuitMessage((int)msg.wParam);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_cs = nullptr;
    DestroyWindow(s.hwnd);
    return s.confirmed;
}

}  // namespace wp
