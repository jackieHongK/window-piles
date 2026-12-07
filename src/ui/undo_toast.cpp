#include "undo_toast.h"

#include <windowsx.h>

#include <algorithm>

#include "common/canvas.h"
#include "common/win_util.h"
#include "ui/popup_base.h"
#include "ui/theme.h"

namespace wp {

namespace {

constexpr int kH = 44, kPad = 16, kGap = 16, kMaxW = 480, kBottom = 24;
constexpr UINT kShowMs = 5000, kAfterHoverMs = 2000;
constexpr UINT_PTR kTimerClose = 1;

struct Toast {
    HWND hwnd = nullptr;
    UINT dpi = 96;
    SIZE size{};
    std::wstring text;
    RECT textRect{}, buttonRect{};
    bool hot = false, inside = false;
    std::function<void()> undo;
};

Toast g_toast;

void Paint(HDC dc) {
    using namespace theme;
    Toast& t = g_toast;
    auto S = [&](int v) { return Scale(v, t.dpi); };
    Canvas c(t.size.cx, t.size.cy);
    c.FillRoundRect({0, 0, t.size.cx, t.size.cy}, 0, kBackground);
    if (!HasDwmRoundedCorners()) c.StrokeRoundRect({0, 0, t.size.cx, t.size.cy}, 0, 1, kBorder);
    c.Text(t.text, t.textRect, kForeground, S(13), false, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (t.hot) c.FillRoundRect(t.buttonRect, S(kRadius), kPrimarySoft);
    c.Text(L"되돌리기", t.buttonRect, kPrimary, S(13), true, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    c.Blit(dc);
}

LRESULT CALLBACK ToastProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    Toast& t = g_toast;
    if (h != t.hwnd) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            Paint(dc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;  // the window the user is working in keeps the focus
        case WM_MOUSEMOVE: {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            bool hot = PtInRect(&t.buttonRect, p) != 0;
            if (!t.inside) {  // reading it: it stays while the pointer is on it
                t.inside = true;
                KillTimer(h, kTimerClose);
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
                TrackMouseEvent(&tme);
            }
            if (hot != t.hot) {
                t.hot = hot;
                InvalidateRect(h, nullptr, FALSE);
            }
            SetCursor(LoadCursorW(nullptr, hot ? IDC_HAND : IDC_ARROW));
            return 0;
        }
        case WM_MOUSELEAVE:
            t.inside = false;
            t.hot = false;
            InvalidateRect(h, nullptr, FALSE);
            SetTimer(h, kTimerClose, kAfterHoverMs, nullptr);
            return 0;
        case WM_LBUTTONUP: {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (!PtInRect(&t.buttonRect, p)) return 0;
            auto undo = std::move(t.undo);
            CloseUndoToast();
            if (undo) undo();
            return 0;
        }
        case WM_TIMER:
            if (wp == kTimerClose) CloseUndoToast();
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

void CloseUndoToast() {
    Toast& t = g_toast;
    t.undo = nullptr;
    if (t.hwnd) {
        HWND h = t.hwnd;
        t.hwnd = nullptr;
        DestroyWindow(h);
    }
}

void ShowUndoToast(const std::wstring& text, POINT at, std::function<void()> undo) {
    CloseUndoToast();
    Toast& t = g_toast;
    t.dpi = DpiForPoint(at);
    auto S = [&](int v) { return Scale(v, t.dpi); };
    t.text = text;
    t.undo = std::move(undo);
    t.hot = t.inside = false;
    int bw = MeasureUiText(L"되돌리기", S(13), true).cx + S(20);
    int tw = std::min<int>(MeasureUiText(text, S(13), false).cx, S(kMaxW) - 2 * S(kPad) - S(kGap) - bw);
    t.size = {S(kPad) + tw + S(kGap) + bw + S(kPad) - S(8), S(kH)};
    t.textRect = {S(kPad), 0, S(kPad) + tw, t.size.cy};
    int bh = S(theme::kControlH);
    t.buttonRect = {t.textRect.right + S(kGap) - S(10), (t.size.cy - bh) / 2, t.size.cx - S(kPad) + S(2), (t.size.cy + bh) / 2};
    RECT work = WorkAreaForPoint(at);
    int x = (work.left + work.right - t.size.cx) / 2, y = work.bottom - S(kBottom) - t.size.cy;
    t.hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                             RegisterPopupClass(L"WindowPilesUndoToast", ToastProc), L"되돌리기", WS_POPUP, x, y,
                             t.size.cx, t.size.cy, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    ApplyRoundedCorners(t.hwnd);
    ShowWindow(t.hwnd, SW_SHOWNOACTIVATE);
    SetTimer(t.hwnd, kTimerClose, kShowMs, nullptr);
}

}  // namespace wp
