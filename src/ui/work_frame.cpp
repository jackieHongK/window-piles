#include "work_frame.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "common/canvas.h"
#include "common/win_util.h"
#include "ui/theme.h"

namespace wp {

namespace {

constexpr int kEdge = 2;      // frame thickness (DIP); was 4, too heavy (user feedback)
constexpr int kTabH = 30;     // tab height (DIP)
constexpr int kTabMargin = 10;  // shadow room around the tab (DIP)
// While a window is dragged, the tab grows into an "add here" target hanging from the top edge, this big;
// its top strip (kSnapLane) is left to Windows' Snap Layouts, so it takes a drop only below that. The drag
// watcher's bars line up under it (interaction/drag_watcher.cpp).
constexpr int kSnapLane = 24, kAddW = 2 * 250 + 16, kAddH = 64;

void RegisterClasses() {
    static bool done = false;
    if (done) return;
    WNDCLASSW e{};
    e.lpfnWndProc = DefWindowProcW;
    e.hInstance = GetModuleHandleW(nullptr);
    e.lpszClassName = L"WindowPilesFrameEdge";
    RegisterClassW(&e);
    WNDCLASSW t{};
    t.lpfnWndProc = DefWindowProcW;
    t.hInstance = GetModuleHandleW(nullptr);
    t.hCursor = LoadCursorW(nullptr, IDC_HAND);
    t.lpszClassName = L"WindowPilesFrameTab";
    RegisterClassW(&t);
    WNDCLASSW g{};
    g.style = CS_HREDRAW | CS_VREDRAW;
    g.lpfnWndProc = DefWindowProcW;
    g.hInstance = GetModuleHandleW(nullptr);
    g.lpszClassName = L"WindowPilesGhost";
    RegisterClassW(&g);
    done = true;
}

HWND MakeEdge(COLORREF color) {
    HWND h = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                             L"WindowPilesFrameEdge", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                             GetModuleHandleW(nullptr), nullptr);
    SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)color);
    SetLayeredWindowAttributes(h, 0, 235, LWA_ALPHA);
    return h;
}

void PaintSolid(HWND h, COLORREF color, COLORREF border = CLR_INVALID, int borderPx = 0) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT rc;
    GetClientRect(h, &rc);
    HBRUSH b = CreateSolidBrush(color);
    FillRect(dc, &rc, b);
    DeleteObject(b);
    if (border != CLR_INVALID && borderPx > 0) {
        HBRUSH bb = CreateSolidBrush(border);
        for (int i = 0; i < borderPx; ++i) {
            RECT r{rc.left + i, rc.top + i, rc.right - i, rc.bottom - i};
            FrameRect(dc, &r, bb);
        }
        DeleteObject(bb);
    }
    EndPaint(h, &ps);
}

}  // namespace

WorkFrame::WorkFrame(Pile& pile, PileHost& host, bool away) : pile_(pile), host_(host), away_(away) {
    RegisterClasses();
    Build();
}

WorkFrame::~WorkFrame() { Destroy(); }

void WorkFrame::Destroy() {
    for (auto& p : parts_) {
        for (HWND e : p.edges)
            if (e) DestroyWindow(e);
        if (p.tab) {
            SetWindowLongPtrW(p.tab, GWLP_USERDATA, 0);
            RemovePropW(p.tab, L"WindowPiles.interrupt");
            RemovePropW(p.tab, L"WindowPiles.strays");
            DestroyWindow(p.tab);
        }
    }
    parts_.clear();
}

void WorkFrame::Hide() {
    for (auto& p : parts_) {
        for (HWND e : p.edges)
            if (e) ShowWindow(e, SW_HIDE);
        if (p.tab) ShowWindow(p.tab, SW_HIDE);
    }
}

void WorkFrame::Build() {
    Destroy();
    // Every monitor that shows one of the pile's windows; the pile's own monitor as a fallback.
    std::vector<HMONITOR> mons;
    for (auto& m : pile_.members) {
        if (m.hidden || !IsWindowVisible(m.hwnd) || IsIconic(m.hwnd)) continue;
        HMONITOR mon = MonitorFromWindow(m.hwnd, MONITOR_DEFAULTTONEAREST);
        if (std::find(mons.begin(), mons.end(), mon) == mons.end()) mons.push_back(mon);
    }
    POINT cursor;
    GetCursorPos(&cursor);
    if (mons.empty()) mons.push_back(MonitorFromPoint(away_ ? cursor : pile_.pos, MONITOR_DEFAULTTONEAREST));

    for (HMONITOR mon : mons) {
        Part p;
        p.monitor = mon;
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(mon, &mi);
        p.monitorRect = mi.rcMonitor;
        p.dpi = DpiForPoint({mi.rcMonitor.left + 1, mi.rcMonitor.top + 1});
        for (auto& e : p.edges) {
            if (away_) break;  // only the tab
            e = MakeEdge(pile_.color);
            SetWindowLongPtrW(e, GWLP_WNDPROC, (LONG_PTR)&WorkFrame::EdgeProc);
        }
        p.tab = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                L"WindowPilesFrameTab", L"작업 중인 더미", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
        SetWindowLongPtrW(p.tab, GWLP_USERDATA, (LONG_PTR)this);
        SetWindowLongPtrW(p.tab, GWLP_WNDPROC, (LONG_PTR)&WorkFrame::TabProc);
        DragAcceptFiles(p.tab, TRUE);  // files dropped on the open pile's tab join it, like on its card
        parts_.push_back(p);
    }
    Update();
}

void WorkFrame::Update() {
    // Rebuild when the set of monitors changed (a window moved to another screen), or one of them moved.
    std::vector<HMONITOR> mons;
    for (auto& m : pile_.members)
        if (!m.hidden && IsWindowVisible(m.hwnd) && !IsIconic(m.hwnd)) {
            HMONITOR mon = MonitorFromWindow(m.hwnd, MONITOR_DEFAULTTONEAREST);
            if (std::find(mons.begin(), mons.end(), mon) == mons.end()) mons.push_back(mon);
        }
    bool same = mons.size() == parts_.size();
    for (auto& p : parts_)
        if (std::find(mons.begin(), mons.end(), p.monitor) == mons.end()) same = false;
    if (mons.empty()) same = true;  // every window minimized: keep the screens it was on
    // A display can keep its handle while it moves, changes resolution or scale (displays coming back one by
    // one after sleep): the rect and DPI are read afresh every time, never trusted from when it was built.
    for (auto& p : parts_) {
        MONITORINFO mi{sizeof(mi)};
        if (!GetMonitorInfoW(p.monitor, &mi) || !EqualRect(&mi.rcMonitor, &p.monitorRect) ||
            DpiForPoint({mi.rcMonitor.left + 1, mi.rcMonitor.top + 1}) != p.dpi)
            same = false;
    }
    if (!same && !rebuilding_) {
        rebuilding_ = true;  // one rebuild per update, even while the displays are still settling
        Build();
        rebuilding_ = false;
        return;
    }

    for (auto& p : parts_) {
        const RECT& r = p.monitorRect;
        int t = Scale(kEdge, p.dpi);
        RECT rects[4] = {{r.left, r.top, r.right, r.top + t},
                         {r.left, r.bottom - t, r.right, r.bottom},
                         {r.left, r.top + t, r.left + t, r.bottom - t},
                         {r.right - t, r.top + t, r.right, r.bottom - t}};
        for (int i = 0; i < 4 && p.edges[i]; ++i) {
            SetWindowLongPtrW(p.edges[i], GWLP_USERDATA, (LONG_PTR)pile_.color);
            SetWindowPos(p.edges[i], HWND_TOPMOST, rects[i].left, rects[i].top, rects[i].right - rects[i].left,
                         rects[i].bottom - rects[i].top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            InvalidateRect(p.edges[i], nullptr, TRUE);
        }
        RenderTab(p);
        SetWindowPos(p.tab, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

void WorkFrame::RenderTab(Part& p) {
    using namespace theme;
    auto S = [&](int v) { return Scale(v, p.dpi); };
    p.interruptR = p.strayR = p.strayX = {};
    if (dropMode_) {
        // Bigger, explicit drop target: "drop the window here to add it to this pile".
        int open = 0;
        for (auto& m : pile_.members) open += !m.hidden;
        // Hanging from the top edge as the tab does, as wide as the "새 더미" / "빼기" pair right below it;
        // the strip at the very top stays Windows' (Snap Layouts), the drop is taken below it.
        std::wstring title = hot_ ? L"놓으면 '" + pile_.name + L"'에 들어가요" : L"＋  여기에 놓아 '" + pile_.name + L"'에 넣기";
        std::wstring sub = L"지금 펼친 더미 · 창 " + std::to_wstring(open) + L"개 작업 중";
        int w = S(kAddW), h = S(kAddH), m = S(kTabMargin), lane = S(kSnapLane);
        Canvas c(w + 2 * m, lane + h + m);
        int radius = S(12);
        RECT card{m, -radius, m + w, lane + h};  // reaches up off the screen: only its bottom corners round
        COLORREF bg = hot_ ? Mix(pile_.color, RGB(0, 0, 0), 0.18) : pile_.color;
        c.Shadow({card.left, 0, card.right, card.bottom}, radius, S(12), S(4), hot_ ? 110 : 80);
        c.FillRoundRect(card, radius, bg);
        COLORREF fg = ContrastText(pile_.color);
        RECT inner{card.left + S(5), lane + S(5), card.right - S(5), card.bottom - S(5)};
        if (hot_) c.StrokeRoundRect(inner, S(9), S(2), fg, 230);
        else c.DashedRoundRect(inner, S(9), std::max(1, S(1) + S(1) / 2), S(6), S(4), fg, 170);
        c.Text(title, {inner.left + S(10), lane + S(11), inner.right - S(10), lane + S(11) + S(24)}, fg, S(16), true,
               DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        c.Text(sub, {inner.left + S(10), lane + S(36), inner.right - S(10), lane + S(36) + S(18)}, fg, S(12), false,
               DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        const RECT& r = p.monitorRect;
        int tx = (r.left + r.right - w) / 2;
        p.tabRect = {tx, r.top + lane, tx + w, r.top + lane + h};  // the drop: below Windows' strip
        p.tabPos = {tx - m, r.top};
        c.Present(p.tab, p.tabPos);
        return;
    }
    int open = 0;
    for (auto& m : pile_.members) open += !m.hidden;
    // Away: "딴 일 중" and the way back. Open: name, count, the bundling offer, "잠깐 딴 일", "접기".
    std::wstring name = away_ ? L"딴 일 중" : pile_.name;
    std::wstring status = away_ ? L"'" + pile_.name + L"' 접어 둠" : L"작업 중 · 창 " + std::to_wstring(open) + L"개";
    std::wstring stray = strays_ > 0 && !away_ ? L"새 창 " + std::to_wstring(strays_) + L"개 따로 묶기" : L"";
    std::wstring interrupt = away_ ? L"" : L"잠깐 딴 일";
    std::wstring fold = away_ ? L"돌아가기 ▾" : L"접기 ▴";
    int nameW = std::min<int>(MeasureUiText(name, S(12), true).cx, S(260));
    int statusW = std::min<int>(MeasureUiText(status, S(12), false).cx, S(260));
    int strayW = stray.empty() ? 0 : MeasureUiText(stray, S(12), true).cx + S(18) + S(20) + S(8);  // + its ×
    int interruptW = interrupt.empty() ? 0 : MeasureUiText(interrupt, S(12), true).cx + S(18) + S(6);
    int foldW = MeasureUiText(fold, S(12), true).cx + S(18);
    int w = S(14) + S(8) + S(8) + nameW + S(10) + statusW + S(12) + strayW + interruptW + foldW + S(6);
    int h = S(kTabH), m = S(kTabMargin);

    Canvas c(w + 2 * m, h + m);
    int radius = S(10);
    RECT tab{m, -radius, m + w, h};  // extends above the screen: only the bottom corners are round
    COLORREF bg = hover_ ? Mix(pile_.color, RGB(0, 0, 0), 0.12) : pile_.color;
    c.Shadow({tab.left, 0, tab.right, tab.bottom}, radius, S(8), S(2), 70);
    c.FillRoundRect(tab, radius, bg);
    if (hot_) c.StrokeRoundRect({tab.left, tab.top, tab.right, tab.bottom}, radius, S(2), kPrimaryFg);
    COLORREF fg = ContrastText(pile_.color);
    COLORREF chip = fg == kForeground ? RGB(0, 0, 0) : RGB(255, 255, 255);
    int x = tab.left + S(14);
    // status dot
    c.FillRoundRect({x, h / 2 - S(4), x + S(8), h / 2 + S(4)}, S(4), fg, 230);
    x += S(8) + S(8);
    c.Text(name, {x, 0, x + nameW, h}, fg, S(12), true, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    x += nameW + S(10);
    c.Text(status, {x, 0, x + statusW, h}, fg, S(12), false, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    x += statusW + S(12);
    if (strayW) {
        // Windows opened meanwhile and left out (the key forgotten): an outlined offer, its × to leave them be.
        RECT r{x, S(5), x + strayW - S(8), h - S(5)};
        c.FillRoundRect(r, S(8), chip, 25);
        c.StrokeRoundRect(r, S(8), std::max(1, S(1)), fg, 200);
        p.strayX = {r.right - S(20), r.top, r.right, r.bottom};
        p.strayR = {r.left, r.top, p.strayX.left, r.bottom};
        c.Text(stray, p.strayR, fg, S(12), true, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        c.Text(L"×", {p.strayX.left - S(4), r.top, p.strayX.right, r.bottom}, fg, S(13), false,
               DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        x += strayW;
    }
    if (interruptW) {
        p.interruptR = {x, S(5), x + interruptW - S(6), h - S(5)};
        c.FillRoundRect(p.interruptR, S(8), chip, hover_ ? 70 : 45);
        c.Text(interrupt, p.interruptR, fg, S(12), true, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        x += interruptW;
    }
    RECT foldR{x, S(5), x + foldW, h - S(5)};
    c.FillRoundRect(foldR, S(8), chip, hover_ ? 70 : 45);
    c.Text(fold, foldR, fg, S(12), true, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    // Where the buttons are (client px, x | y << 16), for the end-to-end test.
    auto at = [](const RECT& r) { return (HANDLE)(INT_PTR)(IsRectEmpty(&r) ? 0 : MAKELONG((r.left + r.right) / 2, (r.top + r.bottom) / 2)); };
    SetPropW(p.tab, L"WindowPiles.interrupt", at(p.interruptR));
    SetPropW(p.tab, L"WindowPiles.strays", at(p.strayR));

    const RECT& r = p.monitorRect;
    int tx = (r.left + r.right - w) / 2;
    p.tabRect = {tx, r.top, tx + w, r.top + h};
    p.tabPos = {tx - m, r.top};
    c.Present(p.tab, p.tabPos);
}

bool WorkFrame::HitTab(POINT pt) const {
    for (auto& p : parts_)
        if (PtInRect(&p.tabRect, pt)) return true;
    return false;
}

void WorkFrame::SetHot(bool hot) {
    if (hot == hot_) return;
    hot_ = hot;
    for (auto& p : parts_) RenderTab(p);
}

void WorkFrame::SetStrays(int count) {
    if (count == strays_) return;
    strays_ = count;
    for (auto& p : parts_) RenderTab(p);
}

void WorkFrame::SetDropMode(bool on) {
    if (on == dropMode_) return;
    dropMode_ = on;
    if (!on) hot_ = false;
    for (auto& p : parts_) RenderTab(p);
}

LRESULT CALLBACK WorkFrame::EdgeProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        PaintSolid(h, (COLORREF)GetWindowLongPtrW(h, GWLP_USERDATA));
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

LRESULT CALLBACK WorkFrame::TabProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = (WorkFrame*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (!self) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_MOUSEMOVE:
            if (!self->hover_) {
                self->hover_ = true;
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
                TrackMouseEvent(&tme);
                for (auto& p : self->parts_) self->RenderTab(p);
            }
            return 0;
        case WM_MOUSELEAVE:
            self->hover_ = false;
            for (auto& p : self->parts_) self->RenderTab(p);
            return 0;
        case WM_LBUTTONUP: {
            DWORD now = GetTickCount();
            if (now - self->lastClickTick_ > GetDoubleClickTime()) {
                self->lastClickTick_ = now;
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                const Part* part = nullptr;
                for (auto& p : self->parts_)
                    if (p.tab == h) part = &p;
                // Each may destroy this frame: nothing may touch `self` afterwards.
                if (self->away_ || (part && PtInRect(&part->interruptR, pt))) self->host_.OnInterruptClick();
                else if (part && PtInRect(&part->strayR, pt)) self->host_.OnStrays(self->pile_, true);
                else if (part && PtInRect(&part->strayX, pt)) self->host_.OnStrays(self->pile_, false);
                else self->host_.OnPileClick(self->pile_);
            }
            return 0;
        }
        case WM_RBUTTONUP: {
            POINT c;
            GetCursorPos(&c);
            self->host_.OnPileMenu(self->pile_, c);
            return 0;
        }
        case WM_DROPFILES:
            self->host_.OnFilesDropped(self->pile_, DroppedPaths((HDROP)wp));
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// ---------------------------------------------------------------------------------------------

namespace {

LRESULT CALLBACK GhostProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        COLORREF c = (COLORREF)GetWindowLongPtrW(h, GWLP_USERDATA);
        PaintSolid(h, theme::Mix(c, RGB(255, 255, 255), 0.82), c, 2);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

void AnimateRects(const std::vector<RECT>& from, const std::vector<RECT>& to, COLORREF color, int durationMs,
                  bool settle) {
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    if (!animate || from.empty() || from.size() != to.size()) return;
    RegisterClasses();
    std::vector<HWND> ghosts;
    for (size_t i = 0; i < from.size(); ++i) {
        HWND g = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                 L"WindowPilesGhost", L"", WS_POPUP, from[i].left, from[i].top,
                                 from[i].right - from[i].left, from[i].bottom - from[i].top, nullptr, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
        SetWindowLongPtrW(g, GWLP_USERDATA, (LONG_PTR)color);
        SetWindowLongPtrW(g, GWLP_WNDPROC, (LONG_PTR)&GhostProc);
        SetLayeredWindowAttributes(g, 0, 165, LWA_ALPHA);
        ShowWindow(g, SW_SHOWNOACTIVATE);
        ghosts.push_back(g);
    }
    // The settle phase: a short sink of 2 px (DPI-scaled) and back after the flight.
    const double settleMs = settle ? 90 : 0;
    const int sink = MulDiv(2, GetDpiForWindow(ghosts[0]), 96);
    double start = NowMs();
    for (;;) {
        double now = NowMs() - start;
        double t = std::min(1.0, now / durationMs);
        double e = 1 - (1 - t) * (1 - t) * (1 - t);  // ease-out cubic
        double st = settleMs > 0 ? std::clamp((now - durationMs) / settleMs, 0.0, 1.0) : 0;
        int dy = (int)std::lround(sink * std::sin(3.14159265 * st));
        HDWP dwp = BeginDeferWindowPos((int)ghosts.size());
        for (size_t i = 0; i < ghosts.size(); ++i) {
            auto L = [e](LONG a, LONG b) { return (int)(a + (b - a) * e); };
            int l = L(from[i].left, to[i].left), tp = L(from[i].top, to[i].top) + dy;
            int r = L(from[i].right, to[i].right), b = L(from[i].bottom, to[i].bottom) + dy;
            if (dwp) dwp = DeferWindowPos(dwp, ghosts[i], HWND_TOPMOST, l, tp, std::max(1, r - l), std::max(1, b - tp),
                                          SWP_NOACTIVATE);
        }
        if (dwp) EndDeferWindowPos(dwp);
        for (HWND g : ghosts) UpdateWindow(g);
        if (now >= durationMs + settleMs) break;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 12, QS_PAINT);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, WM_PAINT, WM_PAINT, PM_REMOVE)) DispatchMessageW(&msg);
    }
    for (HWND g : ghosts) DestroyWindow(g);
}

}  // namespace wp
