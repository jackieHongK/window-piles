#include "resume_card.h"

#include <windowsx.h>

#include <algorithm>

#include "common/canvas.h"
#include "common/win_util.h"
#include "ui/popup_base.h"
#include "ui/theme.h"

namespace wp {

namespace {

constexpr int kW = 380, kPad = 16, kTop = 64;
constexpr UINT kShowMs = 12000, kAfterHoverMs = 3000;
constexpr UINT_PTR kTimerClose = 1;

struct Card {
    HWND hwnd = nullptr;
    UINT dpi = 96;
    SIZE size{};
    ResumeSpec spec;
    RECT closeRect{}, nextRect{};
    int hover = 0;  // 1 close, 2 next step
    bool inside = false;
    std::function<void(const RECT&)> editNext;
};

Card g_card;

int S(int v) { return Scale(v, g_card.dpi); }

// Lays out (paint = false) or draws; returns the height.
int Draw(Canvas* c) {
    using namespace theme;
    Card& k = g_card;
    const ResumeSpec& s = k.spec;
    int w = S(kW), pad = S(kPad), inner = w - 2 * pad;
    if (c) {
        c->FillRoundRect({0, 0, w, k.size.cy}, 0, kBackground);
        if (!HasDwmRoundedCorners()) c->StrokeRoundRect({0, 0, w, k.size.cy}, 0, 1, kBorder);
    }
    int y = pad;
    // "이어서 하기" with the history glyph, and a close button.
    k.closeRect = {w - pad - S(24) + S(6), y - S(4), w - pad + S(6), y + S(20)};
    if (c) {
        c->Glyph(0xE81C, {pad, y, pad + S(16), y + S(16)}, kSubtleFg, S(13));  // History
        c->Text(L"이어서 하기", {pad + S(22), y, w - pad - S(30), y + S(16)}, kSubtleFg, S(kTextSm), true,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (k.hover == 1) c->FillRoundRect(k.closeRect, S(kRadius), kMuted);
        c->Glyph(0xE711, k.closeRect, kMutedFg, S(10));  // Cancel
    }
    y += S(16) + S(10);
    // The pile: its color as a dot, its name.
    int nh = MeasureUiText(s.pileName, S(kTextLg), true).cy;
    if (c) {
        c->FillRoundRect({pad, y + nh / 2 - S(4), pad + S(8), y + nh / 2 + S(4)}, S(4), s.color);
        c->Text(s.pileName, {pad + S(16), y, w - pad, y + nh}, kForeground, S(kTextLg), true,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    y += nh + S(2);
    if (!s.when.empty()) {
        int th = MeasureUiText(s.when, S(kTextSm), false).cy;
        if (c)
            c->Text(L"마지막 작업 · " + s.when, {pad + S(16), y, w - pad, y + th}, kMutedFg, S(kTextSm), false,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        y += th;
    }
    y += S(12);
    if (c) c->FillRoundRect({pad, y, w - pad, y + 1}, 0, kBorder);
    y += S(12);

    auto block = [&](const wchar_t* label, const std::wstring& text, bool muted) {
        int lh = MeasureUiText(label, S(kTextXs), true).cy;
        if (c) c->Text(label, {pad, y, w - pad, y + lh}, kMutedFg, S(kTextXs), true, DT_LEFT | DT_TOP | DT_SINGLELINE);
        y += lh + S(4);
        int th = std::min<int>(MeasureUiText(text, S(kTextMd), false, inner).cy, S(38));  // two lines at most
        RECT r{pad, y, w - pad, y + th};
        if (c)
            c->Text(text, r, muted ? kMutedFg : kForeground, S(kTextMd), false,
                    DT_LEFT | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS);
        y += th + S(12);
        return r;
    };
    if (!s.done.empty()) block(L"지난 작업", s.done, false);
    // The next step: a button-like row (write it, or change it). Its rect is known from the layout pass.
    {
        if (c && k.hover == 2) c->FillRoundRect(k.nextRect, S(kRadius), kMuted);
        int before = y;
        RECT r = block(L"다음 작업", s.next.empty() ? L"누르면 다음에 할 일을 적어요" : s.next, s.next.empty());
        k.nextRect = {pad - S(8), before - S(6), w - pad + S(8), r.bottom + S(6)};
    }
    if (!s.lastTitle.empty()) {
        std::wstring line = L"마지막 창 · " + (s.lastApp.empty() ? s.lastTitle : s.lastApp + L" — " + s.lastTitle);
        int th = MeasureUiText(line, S(kTextSm), false).cy;
        if (c) {
            RECT r{pad - S(8), y - S(4), w - pad + S(8), y + th + S(8)};
            c->FillRoundRect(r, S(kRadius), kMuted);
            c->Text(line, {pad, y, w - pad, y + th + S(4)}, kSubtleFg, S(kTextSm), false,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        y += th + S(8);
    }
    return y + pad - S(4);
}

LRESULT CALLBACK CardProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    Card& k = g_card;
    if (h != k.hwnd) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            Canvas c(k.size.cx, k.size.cy);
            Draw(&c);
            c.Blit(dc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_MOUSEMOVE: {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            int hv = PtInRect(&k.closeRect, p) ? 1 : PtInRect(&k.nextRect, p) ? 2 : 0;
            if (!k.inside) {
                k.inside = true;
                KillTimer(h, kTimerClose);
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
                TrackMouseEvent(&tme);
            }
            if (hv != k.hover) {
                k.hover = hv;
                InvalidateRect(h, nullptr, FALSE);
            }
            SetCursor(LoadCursorW(nullptr, hv ? IDC_HAND : IDC_ARROW));
            return 0;
        }
        case WM_MOUSELEAVE:
            k.inside = false;
            k.hover = 0;
            InvalidateRect(h, nullptr, FALSE);
            SetTimer(h, kTimerClose, kAfterHoverMs, nullptr);
            return 0;
        case WM_LBUTTONUP: {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (PtInRect(&k.nextRect, p)) {
                RECT win;
                GetWindowRect(h, &win);
                RECT r = k.nextRect;
                OffsetRect(&r, win.left, win.top);
                r.bottom = std::max<LONG>(r.bottom, r.top + S(52));
                auto edit = std::move(k.editNext);
                CloseResumeCard();
                if (edit) edit(r);
            } else if (PtInRect(&k.closeRect, p)) {
                CloseResumeCard();
            }
            return 0;
        }
        case WM_TIMER:
            if (wp == kTimerClose) CloseResumeCard();
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

void CloseResumeCard() {
    Card& k = g_card;
    k.editNext = nullptr;
    if (k.hwnd) {
        HWND h = k.hwnd;
        k.hwnd = nullptr;
        DestroyWindow(h);
    }
}

void ShowResumeCard(const ResumeSpec& spec, POINT at, std::function<void(const RECT&)> editNext) {
    CloseResumeCard();
    Card& k = g_card;
    k.dpi = DpiForPoint(at);
    k.spec = spec;
    k.editNext = std::move(editNext);
    k.hover = 0;
    k.inside = false;
    k.size = {S(kW), Draw(nullptr)};
    RECT work = WorkAreaForPoint(at);
    int x = (work.left + work.right - k.size.cx) / 2, y = work.top + S(kTop);  // under the open pile's top tab
    k.hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                             RegisterPopupClass(L"WindowPilesResume", CardProc), L"이어서 하기", WS_POPUP, x, y, k.size.cx,
                             k.size.cy, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    ApplyRoundedCorners(k.hwnd);
    ShowWindow(k.hwnd, SW_SHOWNOACTIVATE);
    SetTimer(k.hwnd, kTimerClose, kShowMs, nullptr);
}

}  // namespace wp
