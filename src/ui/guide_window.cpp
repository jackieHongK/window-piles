#include "guide_window.h"

#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>

#include "app/app_icon.h"
#include "common/canvas.h"
#include "common/win_util.h"
#include "surface/organizer.h"
#include "ui/popup_base.h"
#include "ui/theme.h"
#include "ui/wordmark.h"

namespace wp {

namespace {

// Design system: rows 44+ with the label and a one-line note on the left, the control on the right, rows of a
// section in one bordered group; switches 30 × 18; segmented controls; buttons 28 high.
constexpr int kWidth = 520, kPad = 24, kBadge = 24, kGapStep = 16, kMark = 32;
constexpr int kTabsH = 28, kRowH = 52, kRowPad = 16, kToggleW = 30, kToggleH = 18, kSideW = 60;
constexpr int kDisplayW = 36;
const wchar_t kCaption[] = L"Sideck 설정 · 사용법";  // taskbar / Alt+Tab
const wchar_t kSlogan[] = L"작업별로 창을 접어 두는 데스크톱 도구";
const wchar_t* const kTabs[] = {L"설정", L"사용법"};
const wchar_t* const kSections[] = {L"기본", L"가장자리 패널", L"메모"};
const wchar_t kTipTitle[] = L"알아두면 좋아요";
const wchar_t kTip[] =
    L"컴퓨터를 다시 켜거나 프로그램을 업데이트해도 더미는 그대로 남아요. 그사이 닫힌 앱은 더미 안 '다시 열어야 할 "
    L"창' 목록에 보이고, 누르면 그 앱이 열려요. 그 앱 창을 다시 더미에 넣으면 목록에서 사라져요.\n"
    L"'모든 창 꺼내기'와 'Sideck 종료'는 더미 오른쪽 버튼 메뉴나 화면 오른쪽 아래 트레이 아이콘에 있어요. 프로그램이 "
    L"갑자기 꺼져도 숨겨 둔 창은 자동으로 다시 나타나요.";

// What can be clicked.
enum Hit {
    kHitNone = 0,
    kHitClose,
    kHitButton,
    kHitTab = 10,  // + tab
    kHitAutostart = 20,
    kHitShown,
    kHitOrganizer,
    kHitSlide,
    kHitMarks,
    kHitBullets,
    kHitRest,
    kHitInterrupt,
    kHitBrowserSleep,
    kHitContext,
    kHitAskNext,
    kHitSide = 30,  // + 0 left, 1 right
    kHitFolder = 40,
    kHitIdentify = 49,
    kHitDisplay = 50,  // + display index (left to right)
    kHitTheme = 90,    // + 0 as Windows, 1 light, 2 dark
};

}  // namespace

GuideWindow::~GuideWindow() { Close(); }

void GuideWindow::Close() {
    if (hwnd_) {
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void GuideWindow::Show(Tab tab) {
    tab_ = tab;
    s_ = get_();
    if (hwnd_) {
        Layout();  // displays may have come or gone since
        SetWindowPos(hwnd_, nullptr, 0, 0, size_.cx, size_.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(hwnd_, nullptr, FALSE);
        SetForegroundWindow(hwnd_);
        return;
    }
    steps_ = {
        {L"창 넣기",
         L"창의 제목줄을 잡고 끌면 화면 위쪽에 '＋ 새 더미' 칸이 나타나요. 그 위에 놓으면 창이 쏙 들어가고 화면 "
         L"오른쪽 위에 더미가 생겨요."},
        {L"더 넣기", L"다른 창을 끌어서 더미 위에 놓으면 같은 더미에 함께 들어가요."},
        {L"펼치기",
         L"더미를 한 번 누르면 창들이 원래 자리로 돌아와요. 화면 가장자리에 색 테두리와 맨 위 이름표가 생겨서 "
         L"지금 어떤 작업 중인지 알 수 있어요."},
        {L"접기",
         L"맨 위 이름표를 누르면 창들이 다시 더미 자리로 모여요. 다른 더미를 펼치면 지금 펼친 더미는 자동으로 "
         L"접혀요."},
        {L"가장자리 패널과 메모",
         L"더미 카드를 화면 끝 손잡이로 끌어다 빈 칸에 놓으면 패널에 들어가요. 손잡이나 그 높이의 화면 끝에 "
         L"마우스를 대면 패널이 열리고, '＋ 새 메모'를 누르면 새 메모가 열려요. 손잡이나 패널의 맨 윗줄을 잡고 "
         L"끌면 다른 모니터의 원하는 끝으로 옮겨져요."},
        {L"이름·색 바꾸기", L"더미를 오른쪽 버튼으로 누르고 '이름·색 바꾸기'를 고르세요."},
    };
    POINT center;
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    center = {(work.left + work.right) / 2, (work.top + work.bottom) / 2};
    dpi_ = DpiForPoint(center);
    Layout();
    int x = center.x - size_.cx / 2, y = center.y - size_.cy / 2;
    hwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, RegisterPopupClass(L"WindowPilesGuide", &GuideWindow::Proc),
                            kCaption, WS_POPUP, x, y, size_.cx, size_.cy, nullptr, nullptr, GetModuleHandleW(nullptr),
                            nullptr);
    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, (LONG_PTR)this);
    ApplyRoundedCorners(hwnd_);
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
}

void GuideWindow::Layout() {
    auto S = [this](int v) { return Scale(v, dpi_); };
    int w = S(kWidth), pad = S(kPad);
    closeRect_ = {w - S(12) - S(28), S(12), w - S(12), S(12) + S(28)};
    int y = pad + S(kMark) + S(16);  // brand row: mark + wordmark + slogan
    headerH_ = y;
    tabsRect_ = {pad, y, w - pad, y + S(kTabsH)};
    int half = (tabsRect_.right - tabsRect_.left) / 2;
    tabRects_[0] = {tabsRect_.left + S(2), tabsRect_.top + S(2), tabsRect_.left + half - S(1), tabsRect_.bottom - S(2)};
    tabRects_[1] = {tabsRect_.left + half + S(1), tabsRect_.top + S(2), tabsRect_.right - S(2), tabsRect_.bottom - S(2)};
    contentTop_ = tabsRect_.bottom + S(24);

    // 설정
    rows_.clear();
    sections_.clear();
    groups_.clear();
    y = contentTop_;
    int groupTop = 0;
    auto endGroup = [&] {
        if (groupTop) groups_.push_back({pad, groupTop, w - pad, y});
        groupTop = 0;
    };
    auto section = [&](int i) {
        endGroup();
        sections_.push_back({i, {pad, y, w - pad, y + S(18)}});
        y += S(18 + 8);
        groupTop = y;
    };
    auto row = [&](int hit, std::wstring label, std::wstring note, int controlW, bool orgOnly) {
        Row r{hit, std::move(label), std::move(note)};
        r.rect = {pad, y, w - pad, y + S(kRowH)};
        int ch = hit == kHitFolder ? S(theme::kControlH) : S(kToggleH);
        int right = w - pad - S(kRowPad);
        r.control = {right - controlW, y + (S(kRowH) - ch) / 2, right, y + (S(kRowH) - ch) / 2 + ch};
        r.organizerOnly = orgOnly;
        rows_.push_back(r);
        y += S(kRowH);
    };
    section(0);
    row(kHitAutostart, L"로그인 시 자동 실행", L"켜 두면 로그인할 때 더미가 그대로 돌아와요", S(kToggleW), false);
    row(kHitShown, L"카드와 패널 보이기", L"끄면 '숨기기': 집중할 때 잠시 치워 둬요", S(kToggleW), false);
    row(kHitMarks, L"창에 더미 색 표시", L"펼친 더미의 창마다 위쪽 끝에 더미 색 작은 탭", S(kToggleW), false);
    row(kHitInterrupt, L"끼어들기 키 Win+Alt+Space", L"딴 일이 오면 한 번: 책상을 비워요 · 다시 한 번: 새 더미로 묶고 돌아가요", S(kToggleW), false);
    row(kHitRest, L"더미 속 앱 쉬게 하기", L"메모리는 먼저 내주고 전력은 아껴요 · 바쁜 앱은 그대로", S(kToggleW), false);
    row(kHitBrowserSleep, L"접은 크롬 창 탭 잠재우기",
        s_.browserLinks > 0 ? L"Sideck 확장 연결됨 · 접을 때 안 보는 탭의 메모리를 비워요"
                            : L"크롬에 Sideck 확장(함께 든 extension 폴더)을 설치하면 동작해요",
        S(kToggleW), false);
    row(kHitContext, L"작업 맥락 기록", L"쓴 창의 제목·주소를 이 PC에만 남겨요 · 다시 펼치면 멈춘 곳 알림", S(kToggleW), false);
    row(kHitAskNext, L"접을 때 이어서 할 일 묻기", L"10분 넘게 일한 더미를 접으면 한 줄 · Esc로 건너뛰기", S(kToggleW), false);
    row(kHitTheme, L"화면 테마", L"'시스템'은 Windows 앱 모드를 따라가요", 3 * S(kSideW) + 2 * S(2), false);
    for (int i = 0; i < 3; ++i) {
        int x = rows_.back().control.left + i * (S(kSideW) + S(2));
        themeRects_[i] = {x, rows_.back().control.top - S(4), x + S(kSideW), rows_.back().control.bottom + S(4)};
    }
    endGroup();
    y += S(24);
    section(1);
    row(kHitOrganizer, L"가장자리 패널 사용", L"화면 끝에 더미를 모아 두는 패널", S(kToggleW), false);
    // Which display, then which edge of it. Grabbing the bookmark or the open drawer and dropping it on
    // another screen does the same.
    displays_ = ListDisplays();
    int idW = MeasureUiText(L"식별", S(13), true).cx + S(20), n = std::max<int>(1, (int)displays_.size());
    std::wstring primaryNote = L"손잡이나 패널 맨 윗줄을 끌어 옮겨도 돼요";
    for (size_t i = 0; i < displays_.size(); ++i)
        if (displays_[i].primary && displays_.size() > 1) primaryNote += L" · " + std::to_wstring(i + 1) + L"번이 주 화면";
    row(kHitDisplay, L"디스플레이", primaryNote, n * S(kDisplayW) + (n - 1) * S(2) + S(12) + idW, true);
    displayRects_.clear();
    for (int i = 0; i < (int)displays_.size(); ++i) {
        int x = rows_.back().control.left + i * (S(kDisplayW) + S(2));
        displayRects_.push_back({x, rows_.back().control.top - S(4), x + S(kDisplayW), rows_.back().control.bottom + S(4)});
    }
    identifyRect_ = {rows_.back().control.right - idW, rows_.back().control.top - S(4), rows_.back().control.right,
                     rows_.back().control.bottom + S(4)};
    row(kHitSide, L"놓을 위치", L"그 화면의 왼쪽 또는 오른쪽 끝", 2 * S(kSideW) + S(2), true);
    sideRects_[0] = {rows_.back().control.left, rows_.back().control.top - S(4), rows_.back().control.left + S(kSideW),
                     rows_.back().control.bottom + S(4)};
    sideRects_[1] = {sideRects_[0].right + S(2), sideRects_[0].top, sideRects_[0].right + S(2) + S(kSideW), sideRects_[0].bottom};
    row(kHitSlide, L"패널이 밀려 나오기", L"끄면 바로 나타나요", S(kToggleW), true);
    endGroup();
    y += S(24);
    section(2);
    int fw = MeasureUiText(L"폴더 열기", S(13), true).cx + S(24);
    row(kHitFolder, L"메모 폴더", L"", fw, false);
    folderButton_ = rows_.back().control;
    folderRect_ = {pad + S(kRowPad), rows_.back().rect.top + S(26), folderButton_.left - S(12), rows_.back().rect.top + S(44)};
    row(kHitBullets, L"목록을 동그란 불릿으로", L"'- ' 목록을 •로 보여 줘요 · Tab으로 들여쓰기", S(kToggleW), false);
    endGroup();
    int settingsBottom = y;

    // 사용법
    y = contentTop_;
    int textX = pad + S(kBadge) + S(14);
    int textW = w - textX - pad;
    for (auto& s : steps_) {
        int th = MeasureUiText(s.title, S(13), true).cy;
        int dh = MeasureUiText(s.text, S(13), false, textW).cy;
        s.badge = {pad, y, pad + S(kBadge), y + S(kBadge)};
        s.titleRect = {textX, y + (S(kBadge) - th) / 2, w - pad, y + (S(kBadge) - th) / 2 + th};
        s.textRect = {textX, s.titleRect.bottom + S(4), textX + textW, s.titleRect.bottom + S(4) + dh};
        y = s.textRect.bottom + S(kGapStep);
    }
    y += S(2);
    int tipPad = S(14);
    int tipTitleH = MeasureUiText(kTipTitle, S(13), true).cy;
    int tipTextH = MeasureUiText(kTip, S(13), false, w - 2 * pad - 2 * tipPad).cy;
    tipRect_ = {pad, y, w - pad, y + tipPad + tipTitleH + S(4) + tipTextH + tipPad};
    tipTitleRect_ = {pad + tipPad, y + tipPad, w - pad - tipPad, y + tipPad + tipTitleH};
    tipTextRect_ = {pad + tipPad, tipTitleRect_.bottom + S(4), w - pad - tipPad, tipTitleRect_.bottom + S(4) + tipTextH};
    int usageBottom = tipRect_.bottom;

    // One size for both tabs, so switching doesn't move the window.
    y = std::max(settingsBottom, usageBottom) + S(22);
    int bw = std::max(MeasureUiText(L"닫기", S(13), true).cx, MeasureUiText(L"알겠어요", S(13), true).cx) + S(24);
    buttonRect_ = {w - pad - bw, y, w - pad, y + S(theme::kControlH)};
    size_ = {w, buttonRect_.bottom + pad};
}

void GuideWindow::Paint(HDC dc) {
    using namespace theme;
    auto S = [this](int v) { return Scale(v, dpi_); };
    Canvas c(size_.cx, size_.cy);
    c.FillRoundRect({0, 0, size_.cx, size_.cy}, 0, kBackground);
    if (!HasDwmRoundedCorners()) c.StrokeRoundRect({0, 0, size_.cx, size_.cy}, 0, 1, kBorder);
    int pad = S(kPad), w = size_.cx;

    // Brand row: the mark, the wordmark and the slogan.
    DrawMark(c, pad, pad, S(kMark));
    int bx = pad + S(kMark) + S(12);
    SIZE ws = WordmarkSize(S(15)), sl = c.MeasureText(kSlogan, S(12), false);
    int by = pad + (S(kMark) - ws.cy - S(4) - sl.cy) / 2;
    DrawWordmark(c, bx, by, ws.cy, kForeground);
    c.Text(kSlogan, {bx, by + ws.cy + S(4), w - pad, by + ws.cy + S(4) + sl.cy}, kMutedFg, S(12), false,
           DT_LEFT | DT_TOP | DT_SINGLELINE);
    if (hover_ == kHitClose) c.FillRoundRect(closeRect_, S(kRadius), kMuted);
    c.Glyph(0xE711, closeRect_, hover_ == kHitClose ? kForeground : kMutedFg, S(10));  // Cancel

    // Tabs: 설정 | 사용법, a segmented control.
    c.FillRoundRect(tabsRect_, S(kRadius), kActive);
    for (int i = 0; i < 2; ++i) {
        bool on = (int)tab_ == i;
        if (on) {
            c.FillRoundRect(tabRects_[i], S(kRadiusSm), kBackground);
            c.StrokeRoundRect(tabRects_[i], S(kRadiusSm), 1, kBorder);
        }
        c.Text(kTabs[i], tabRects_[i], on || hover_ == kHitTab + i ? kForeground : kSubtleFg, S(13), on,
               DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    if (tab_ == Tab::Settings) {
        for (auto& [i, r] : sections_)
            c.Text(kSections[i], r, kSubtleFg, S(12), true, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        for (const RECT& g : groups_) {
            c.FillRoundRect(g, S(kRadiusLg), kBackground);
            c.StrokeRoundRect(g, S(kRadiusLg), 1, kBorder);
        }
        for (size_t ri = 0; ri < rows_.size(); ++ri) {
            const Row& r = rows_[ri];
            bool off = r.organizerOnly && !s_.organizer;
            bool firstInGroup = false;
            for (const RECT& g : groups_) firstInGroup |= g.top == r.rect.top;
            if (!firstInGroup) c.FillRoundRect({r.rect.left + 1, r.rect.top, r.rect.right - 1, r.rect.top + 1}, 0, kBorder);
            int lx = r.rect.left + S(kRowPad);
            RECT lr{lx, r.rect.top + S(8), r.control.right > r.control.left ? r.control.left - S(12) : r.rect.right - S(kRowPad),
                    r.rect.top + S(27)};
            c.Text(r.label, lr, kForeground, S(13), true, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            if (!r.note.empty())
                c.Text(r.note, {lr.left, lr.bottom, lr.right, lr.bottom + S(18)}, kMutedFg, S(12), false,
                       DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            if (r.hit == kHitAutostart || r.hit == kHitShown || r.hit == kHitMarks || r.hit == kHitRest || r.hit == kHitInterrupt || r.hit == kHitBullets || r.hit == kHitOrganizer ||
                r.hit == kHitSlide || r.hit == kHitBrowserSleep || r.hit == kHitContext || r.hit == kHitAskNext) {
                bool on = r.hit == kHitAutostart ? s_.autostart : r.hit == kHitShown ? s_.shown
                          : r.hit == kHitMarks ? s_.marks : r.hit == kHitRest ? s_.rest : r.hit == kHitBrowserSleep ? s_.browserSleep : r.hit == kHitContext ? s_.contextLog : r.hit == kHitAskNext ? s_.askNext : r.hit == kHitInterrupt ? s_.interrupt : r.hit == kHitBullets ? s_.roundBullets : r.hit == kHitOrganizer ? s_.organizer : s_.slide;
                const RECT& t = r.control;
                c.FillRoundRect(t, S(kToggleH / 2), on ? kPrimary : kBorderStrong);
                int k = S(kToggleH - 4);
                int kx = on ? t.right - S(2) - k : t.left + S(2);
                c.FillRoundRect({kx, t.top + S(2), kx + k, t.top + S(2) + k}, k / 2, kBackground);
            } else if (r.hit == kHitSide || r.hit == kHitDisplay || r.hit == kHitTheme) {
                // Segmented: the chosen one raised on the track (surface, hairline), not filled with the accent.
                bool side = r.hit == kHitSide, look = r.hit == kHitTheme;
                int n = look ? 3 : side ? 2 : (int)displayRects_.size();
                const RECT* seg = look ? themeRects_ : side ? sideRects_ : displayRects_.data();
                if (n > 0) {
                    RECT track{seg[0].left - S(2), seg[0].top - S(2), seg[n - 1].right + S(2), seg[0].bottom + S(2)};
                    c.FillRoundRect(track, S(kRadius), kActive);
                }
                for (int i = 0; i < n; ++i) {
                    bool on = look ? s_.theme == i : side ? s_.right == (i == 1) : s_.monitor == displays_[i].device;
                    int hit = (look ? kHitTheme : side ? kHitSide : kHitDisplay) + i;
                    if (on) {
                        c.FillRoundRect(seg[i], S(kRadiusSm), kBackground);
                        c.StrokeRoundRect(seg[i], S(kRadiusSm), 1, kBorder);
                    }
                    const wchar_t* const looks[] = {L"시스템", L"라이트", L"다크"};
                    std::wstring t = look ? looks[i] : side ? (i ? L"오른쪽" : L"왼쪽") : std::to_wstring(i + 1);
                    c.Text(t, seg[i], on || hover_ == hit ? kForeground : kSubtleFg, S(13), on, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                }
                if (r.hit == kHitDisplay) {
                    c.FillRoundRect(identifyRect_, S(kRadius), hover_ == kHitIdentify ? kMuted : kBackground);
                    c.StrokeRoundRect(identifyRect_, S(kRadius), 1, kBorderStrong);
                    c.Text(L"식별", identifyRect_, kForeground, S(13), true, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                }
            } else if (r.hit == kHitFolder) {
                c.Text(s_.memoDir, folderRect_, kMutedFg, S(12), false, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_PATH_ELLIPSIS);
                c.FillRoundRect(folderButton_, S(kRadius), hover_ == kHitFolder ? kMuted : kBackground);
                c.StrokeRoundRect(folderButton_, S(kRadius), 1, kBorderStrong);
                c.Text(L"폴더 열기", folderButton_, kForeground, S(13), true, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
            if (off) c.FillRoundRect({r.rect.left + 1, r.rect.top + 1, r.rect.right - 1, r.rect.bottom - 1}, 0, kBackground, 160);  // the panel is off: these wait
        }
    } else {
        for (size_t i = 0; i < steps_.size(); ++i) {
            const Step& s = steps_[i];
            c.FillRoundRect(s.badge, S(kBadge / 2), kActive);
            c.Text(std::to_wstring(i + 1), s.badge, kSubtleFg, S(12), true, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            c.Text(s.title, s.titleRect, kForeground, S(13), true, DT_LEFT | DT_TOP | DT_SINGLELINE);
            c.Text(s.text, s.textRect, kSubtleFg, S(13), false, DT_LEFT | DT_TOP | DT_WORDBREAK);
        }
        c.FillRoundRect(tipRect_, S(kRadiusLg), kBg);
        c.StrokeRoundRect(tipRect_, S(kRadiusLg), 1, kBorder);
        c.Text(kTipTitle, tipTitleRect_, kForeground, S(13), true, DT_LEFT | DT_TOP | DT_SINGLELINE);
        c.Text(kTip, tipTextRect_, kSubtleFg, S(13), false, DT_LEFT | DT_TOP | DT_WORDBREAK);
    }

    // Closing is not this window's main action: a secondary (bordered) button, not the accent.
    c.FillRoundRect(buttonRect_, S(kRadius), hover_ == kHitButton ? kMuted : kBackground);
    c.StrokeRoundRect(buttonRect_, S(kRadius), 1, kBorderStrong);
    c.Text(tab_ == Tab::Usage ? L"알겠어요" : L"닫기", buttonRect_, kForeground, S(13), true, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    c.Blit(dc);
}

int GuideWindow::HitAt(POINT p) const {
    if (PtInRect(&closeRect_, p)) return kHitClose;
    if (PtInRect(&buttonRect_, p)) return kHitButton;
    for (int i = 0; i < 2; ++i)
        if (PtInRect(&tabRects_[i], p)) return kHitTab + i;
    if (tab_ != Tab::Settings) return kHitNone;
    for (const Row& r : rows_) {
        if (r.organizerOnly && !s_.organizer) continue;
        if (r.hit == kHitSide) {
            for (int i = 0; i < 2; ++i)
                if (PtInRect(&sideRects_[i], p)) return kHitSide + i;
        } else if (r.hit == kHitTheme) {
            for (int i = 0; i < 3; ++i)
                if (PtInRect(&themeRects_[i], p)) return kHitTheme + i;
        } else if (r.hit == kHitDisplay) {
            for (int i = 0; i < (int)displayRects_.size(); ++i)
                if (PtInRect(&displayRects_[i], p)) return kHitDisplay + i;
            if (PtInRect(&identifyRect_, p)) return kHitIdentify;
        } else if (r.hit == kHitFolder) {
            if (PtInRect(&folderButton_, p)) return kHitFolder;
        } else if (PtInRect(&r.rect, p)) {
            return r.hit;  // a toggle row: anywhere on it
        }
    }
    return kHitNone;
}

void GuideWindow::Click(int hit) {
    if (hit == kHitClose || hit == kHitButton) {
        Close();
        return;
    }
    if (hit >= kHitTab && hit < kHitTab + 2) {
        tab_ = (Tab)(hit - kHitTab);
    } else if (hit == kHitFolder) {
        ShellExecuteW(nullptr, L"open", s_.memoDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    } else if (hit == kHitIdentify) {
        IdentifyDisplays();
        return;
    } else if (hit) {
        AppSettings next = s_;
        if (hit == kHitAutostart) next.autostart = !next.autostart;
        else if (hit == kHitShown) next.shown = !next.shown;
        else if (hit == kHitMarks) next.marks = !next.marks;
        else if (hit == kHitRest) next.rest = !next.rest;
        else if (hit == kHitBrowserSleep) next.browserSleep = !next.browserSleep;
        else if (hit == kHitContext) next.contextLog = !next.contextLog;
        else if (hit == kHitAskNext) next.askNext = !next.askNext;
        else if (hit == kHitInterrupt) next.interrupt = !next.interrupt;
        else if (hit == kHitBullets) next.roundBullets = !next.roundBullets;
        else if (hit == kHitOrganizer) next.organizer = !next.organizer;
        else if (hit == kHitSlide) next.slide = !next.slide;
        else if (hit == kHitSide || hit == kHitSide + 1) next.right = hit == kHitSide + 1;
        else if (hit >= kHitTheme && hit < kHitTheme + 3) next.theme = hit - kHitTheme;
        else if (hit >= kHitDisplay && hit < kHitDisplay + (int)displays_.size()) next.monitor = displays_[hit - kHitDisplay].device;
        set_(next);
        s_ = get_();  // as it really is now
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

LRESULT CALLBACK GuideWindow::Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = (GuideWindow*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (!self) return DefWindowProcW(h, msg, wp, lp);
    return self->Handle(msg, wp, lp);
}

LRESULT GuideWindow::Handle(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd_, &ps);
            Paint(dc);
            EndPaint(hwnd_, &ps);
            return 0;
        }
        case WM_NCHITTEST: {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd_, &p);
            if (p.y < headerH_ && !PtInRect(&closeRect_, p)) return HTCAPTION;  // drag by the header
            return HTCLIENT;
        }
        case WM_MOUSEMOVE: {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            int h = HitAt(p);
            if (h != hover_) {
                hover_ = h;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            SetCursor(LoadCursorW(nullptr, h ? IDC_HAND : IDC_ARROW));
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
            return 0;
        }
        case WM_MOUSELEAVE:
            hover_ = 0;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        case WM_LBUTTONUP:
            Click(HitAt({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}));
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE || wp == VK_RETURN) Close();
            return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

}  // namespace wp
