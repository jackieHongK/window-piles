#include "app.h"

#include <dwmapi.h>
#include <shlwapi.h>
#include <wtsapi32.h>

#include <algorithm>
#include <cwctype>
#include <map>

#include "activity/activity_log.h"
#include "activity/context_journal.h"
#include "app/browser_protocol.h"
#include "app/relaunch.h"
#include "app/app_icon.h"
#include "common/displays.h"
#include "common/json.h"
#include "common/win_util.h"
#include "groups/pile_context.h"
#include "groups/pile_store.h"
#include "recovery/journal.h"
#include "groups/unread.h"
#include "notes/memo_store.h"
#include "notes/memo_window.h"
#include "ui/inline_rename.h"
#include "ui/menu.h"
#include "ui/pile_editor.h"
#include "ui/close_confirm.h"
#include "ui/undo_toast.h"
#include "ui/resume_card.h"
#include "ui/theme.h"

namespace wp {

namespace {

constexpr UINT WM_APP_TRAY = WM_APP + 1;
constexpr UINT WM_APP_MEMBER_GONE = WM_APP + 2;
constexpr UINT WM_APP_MEMBER_SHOWN = WM_APP + 3;
constexpr UINT_PTR kTimerVerify = 1;
constexpr UINT_PTR kTimerIdle = 2;
constexpr UINT_PTR kTimerPersist = 3;
constexpr UINT_PTR kTimerGoneRetry = 4;
constexpr UINT_PTR kTimerToFront = 5;
constexpr UINT_PTR kTimerReclaimNote = 6;
constexpr UINT_PTR kTimerReclaimFold = 7;
constexpr UINT_PTR kTimerRevalidate = 8;
constexpr UINT_PTR kTimerActivity = 9;
constexpr UINT_PTR kTimerAdopt = 10;  // an app started from a card showed no new window: take its window in
constexpr UINT WM_APP_RECLAIM = WM_APP + 4;
constexpr UINT WM_APP_TITLE = WM_APP + 5;
constexpr UINT WM_APP_FLUSH = WM_APP + 6;  // deferred redraws and journal write (one per burst)
constexpr UINT WM_APP_BACKGROUND = WM_APP + 8;  // an app that stepped back came to the front
constexpr UINT WM_APP_HIDDEN_FRONT = WM_APP + 7;  // a folded window became the foreground window
constexpr UINT_PTR kTimerHiddenFront = 11;      // ... checked a moment later (OnHiddenActivated)
constexpr UINT_PTR kTimerDisplaySettle = 12;    // a few re-checks while displays come and go (DisplaySettleTick)
constexpr int kDisplaySettleTicks = 8;          // ... one a second, for this many seconds after the last change
constexpr UINT WM_APP_APPBAR = WM_APP + 20;      // Explorer's app bar notifications (ABN_FULLSCREENAPP)
constexpr UINT WM_APP_FULLSCREEN = WM_APP + 21;  // the foreground window changed: a full-screen app?
constexpr UINT_PTR kTimerFullscreen = 13;        // ... looked at a moment later, once per burst
constexpr UINT_PTR kTimerCloseAll = 14;          // 창 모두 닫기: the windows are out, ask them to close
constexpr UINT_PTR kTimerCloseCheck = 15;        // ... and later, which are still open
constexpr UINT_PTR kTimerBrowserTab = 16;        // a link's tab, looked at again once its window is known
constexpr UINT WM_APP_FOREGROUND = WM_APP + 23;  // the window in front changed (work context)
constexpr UINT WM_APP_ASK_NEXT = WM_APP + 24;    // a pile was folded after real work: ask for the next step
constexpr UINT WM_APP_CAPTURED = WM_APP + 22;    // a fold's previews are in (SnapshotEngine::CaptureAsync)
// How long after start-up windows reopened by their apps are put back into their piles.
constexpr double kReclaimWindowMs = 15 * 60 * 1000;
constexpr UINT kTrayId = 1;
constexpr int kHotkeyInterrupt = 1;  // Win+Alt+Space (App::Interrupt)
constexpr int kAnimMs = 240;  // brand motion: 240 ms ease-out (+ a 2 px settle when folding)
constexpr DWORD kIdleMs = 5 * 60 * 1000;  // no input for this long: not counted as work time
constexpr DWORD kFlashGraceMs = 3000;      // flashes this soon after folding are ignored for badges
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"WindowPiles";

enum MenuId : UINT {
    kMenuToggle = 100,
    kMenuStyle,
    kMenuDissolve,
    kMenuClearMissing,
    kMenuRestoreAll,
    kMenuHelp,  // 설정 · 사용법
    kMenuQuit,
    kMenuStats,
    kMenuDock,
    kMenuOrganizer,
    kMenuMemoFolder,
    kMenuOnTop,
    kMenuHideUi,
    kMenuInterrupt,
    kMenuCloseAll,
    kMenuNext,
    kMenuStatus,
    kMenuStatusAuto = 200,  // + PileStatus
};

std::wstring FileName(const std::wstring& path) {
    size_t slash = path.find_last_of(L'\\');
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::wstring Lower(std::wstring s) {
    for (auto& ch : s) ch = (wchar_t)towlower(ch);
    return s;
}

std::wstring FriendlyAppName(const std::wstring& exe) {
    static const std::map<std::wstring, std::wstring> names = {
        {L"chrome.exe", L"크롬"},        {L"msedge.exe", L"엣지"},         {L"explorer.exe", L"탐색기"},
        {L"notepad.exe", L"메모장"},     {L"excel.exe", L"엑셀"},          {L"winword.exe", L"워드"},
        {L"powerpnt.exe", L"파워포인트"}, {L"code.exe", L"VS Code"},        {L"windowsterminal.exe", L"터미널"},
        {L"kakaotalk.exe", L"카카오톡"},  {L"firefox.exe", L"파이어폭스"}, {L"outlook.exe", L"아웃룩"},
        {L"olk.exe", L"아웃룩"},          {L"hwp.exe", L"한글"},            {L"applicationframehost.exe", L"앱"},
    };
    auto it = names.find(Lower(exe));
    if (it != names.end()) return it->second;
    std::wstring base = exe;
    size_t dot = base.find_last_of(L'.');
    if (dot != std::wstring::npos) base = base.substr(0, dot);
    return base.empty() ? L"창" : base;
}

bool IsShellWindow(HWND h) {
    static const wchar_t* classes[] = {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
                                       L"Windows.UI.Core.CoreWindow", L"XamlExplorerHostIslandWindow"};
    std::wstring cls = WindowClass(h);
    for (auto* c : classes)
        if (cls == c) return true;
    return false;
}

DWORD IntegrityLevel(HANDLE token) {
    DWORD size = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
    std::vector<BYTE> buf(size);
    if (!size || !GetTokenInformation(token, TokenIntegrityLevel, buf.data(), size, &size)) return 0;
    auto* tml = (TOKEN_MANDATORY_LABEL*)buf.data();
    return *GetSidSubAuthority(tml->Label.Sid, *GetSidSubAuthorityCount(tml->Label.Sid) - 1);
}

// True when we can't safely control the process (elevated/protected): UIPI would block us anyway.
bool IsHigherIntegrity(DWORD pid) {
    static DWORD ours = [] {
        HANDLE t = nullptr;
        DWORD il = 0;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) il = IntegrityLevel(t), CloseHandle(t);
        return il;
    }();
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return true;
    HANDLE t = nullptr;
    bool higher = true;
    if (OpenProcessToken(p, TOKEN_QUERY, &t)) {
        higher = IntegrityLevel(t) > ours;
        CloseHandle(t);
    }
    CloseHandle(p);
    return higher;
}

void CopyTrunc(wchar_t* dst, size_t cap, const std::wstring& src) { wcsncpy_s(dst, cap, src.c_str(), _TRUNCATE); }

bool HasArea(const RECT& r) { return r.right > r.left && r.bottom > r.top; }

// Where a hidden member will appear again (screen px), for the spreading animation.
RECT RestoreRectOf(const Member& m) {
    if (m.placement.showCmd == SW_SHOWMINIMIZED) return {};
    if (HasArea(m.lastRect)) return m.lastRect;
    return m.placement.rcNormalPosition;
}

JournalEntry EntryOf(const Member& m) {
    JournalEntry e;
    e.hwnd = (uint64_t)(uintptr_t)m.hwnd;
    e.pid = m.pid;
    e.createTime = m.createTime;
    e.className = m.className;
    e.wp = m.placement;
    return e;
}

// `windows` sorted front-most first, as they overlap on screen right now (one pass over the
// top-level windows, which EnumWindows lists in z-order).
std::vector<HWND> FrontToBack(const std::vector<HWND>& windows) {
    struct Ctx {
        const std::vector<HWND>* want;
        std::vector<HWND> out;
    } ctx{&windows, {}};
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto* c = (Ctx*)lp;
        if (std::find(c->want->begin(), c->want->end(), h) != c->want->end()) c->out.push_back(h);
        return c->out.size() < c->want->size();
    }, (LPARAM)&ctx);
    for (HWND h : windows)  // not top-level any more (shouldn't happen): keep them, at the back
        if (std::find(ctx.out.begin(), ctx.out.end(), h) == ctx.out.end()) ctx.out.push_back(h);
    return ctx.out;
}

// rcNormalPosition is in workspace coordinates (relative to the primary monitor's work area);
// the offset to screen coordinates is the taskbar's room on that side.
POINT WorkspaceOffset() {
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
    return {mi.rcWork.left - mi.rcMonitor.left, mi.rcWork.top - mi.rcMonitor.top};
}

void MoveHiddenTo(HWND h, const WINDOWPLACEMENT& wp) {
    if (wp.showCmd == SW_SHOWMINIMIZED) return;
    RECT r = wp.rcNormalPosition;
    if (r.right <= r.left || r.bottom <= r.top) return;
    POINT o = WorkspaceOffset();
    SetWindowPos(h, nullptr, r.left + o.x, r.top + o.y, r.right - r.left, r.bottom - r.top,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

// A window must come back mostly on screen: if less than half of it would be visible (a monitor was
// unplugged, the resolution changed, it was put away hanging off an edge), move it — and shrink it if
// needed — into the nearest work area.
void KeepOnScreen(WINDOWPLACEMENT& wp) {
    POINT o = WorkspaceOffset();
    RECT s = wp.rcNormalPosition;
    OffsetRect(&s, o.x, o.y);
    int w = s.right - s.left, h = s.bottom - s.top;
    if (w <= 0 || h <= 0) return;
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromRect(&s, MONITOR_DEFAULTTONEAREST), &mi);
    RECT vis{};
    IntersectRect(&vis, &s, &mi.rcWork);
    if ((long long)(vis.right - vis.left) * (vis.bottom - vis.top) * 2 >= (long long)w * h) return;
    const RECT& work = mi.rcWork;
    w = std::min<int>(w, work.right - work.left);
    h = std::min<int>(h, work.bottom - work.top);
    int x = std::clamp<int>(s.left, work.left, work.right - w), y = std::clamp<int>(s.top, work.top, work.bottom - h);
    wp.rcNormalPosition = {x - o.x, y - o.y, x - o.x + w, y - o.y + h};
}

// The "reopen" list keeps the most recent entries only: it would otherwise grow with every reboot.
constexpr size_t kMaxMissing = 20;
void TrimMissing(Pile& pile) {
    if (pile.missing.size() > kMaxMissing)
        pile.missing.erase(pile.missing.begin(), pile.missing.end() - kMaxMissing);
}

std::wstring FlagPath(const wchar_t* name) { return AppDataDir() + L"\\" + name; }
bool FlagExists(const wchar_t* name) { return GetFileAttributesW(FlagPath(name).c_str()) != INVALID_FILE_ATTRIBUTES; }
Organizer::Place LoadOrganizerPlace() {
    std::wstring ini = FlagPath(L"organizer.ini");
    Organizer::Place p;
    wchar_t buf[64] = {};
    GetPrivateProfileStringW(L"organizer", L"side", L"right", buf, 64, ini.c_str());
    p.right = wcscmp(buf, L"left") != 0;
    p.yPermille = (int)GetPrivateProfileIntW(L"organizer", L"y", 500, ini.c_str());
    GetPrivateProfileStringW(L"organizer", L"monitor", L"", buf, 64, ini.c_str());
    p.monitor = buf;
    p.slide = GetPrivateProfileIntW(L"organizer", L"slide", 1, ini.c_str()) != 0;
    p.pinned = GetPrivateProfileIntW(L"organizer", L"pinned", 0, ini.c_str()) != 0;
    WritePrivateProfileStringW(L"organizer", L"material", nullptr, ini.c_str());  // left by versions with materials
    return p;
}

void SaveOrganizerPlace(const Organizer::Place& p) {
    std::wstring ini = FlagPath(L"organizer.ini");
    WritePrivateProfileStringW(L"organizer", L"side", p.right ? L"right" : L"left", ini.c_str());
    WritePrivateProfileStringW(L"organizer", L"y", std::to_wstring(p.yPermille).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"organizer", L"monitor", p.monitor.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"organizer", L"slide", p.slide ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"organizer", L"pinned", p.pinned ? L"1" : L"0", ini.c_str());
}

// The display the organizer is on: the remembered one while it is connected, the primary otherwise
// (as the organizer itself falls back).
std::wstring OrganizerDisplay(const Organizer::Place& p) {
    for (const DisplayInfo& d : ListDisplays())
        if (d.device == p.monitor) return d.device;
    return PrimaryDisplay();
}

// Which displays there are and where: changes when one is plugged in, unplugged or rearranged.
std::wstring DisplaysKey() {
    std::wstring key;
    for (const DisplayInfo& d : ListDisplays())
        key += d.device + L"|" + std::to_wstring(d.monitor.left) + L"," + std::to_wstring(d.monitor.top) + L"," +
               std::to_wstring(d.monitor.right) + L"," + std::to_wstring(d.monitor.bottom) + L";";
    return key;
}

void SetFlag(const wchar_t* name, bool on) {
    if (on) {
        HANDLE f = CreateFileW(FlagPath(name).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    } else {
        DeleteFileW(FlagPath(name).c_str());
    }
}

}  // namespace

bool PrefersDark() {
    if (FlagExists(L"theme.dark")) return true;
    if (FlagExists(L"theme.light")) return false;
    return theme::SystemPrefersDark();
}

App* App::instance_ = nullptr;

App::App() { instance_ = this; }

App::~App() {
    if (objectHook_) UnhookWinEvent(objectHook_);
    if (foregroundHook_) UnhookWinEvent(foregroundHook_);
    if (nameHook_) UnhookWinEvent(nameHook_);
    for (auto& [pid, hook] : titleHooks_) UnhookWinEvent(hook);
    if (main_) DeregisterShellHookWindow(main_);
    if (appBar_) {
        APPBARDATA abd{sizeof(abd)};
        abd.hWnd = main_;
        SHAppBarMessage(ABM_REMOVE, &abd);
    }
    CloseUndoToast();
    CloseResumeCard();
    EndFocusSpan();
    drag_.reset();
    marks_.reset();
    frame_.reset();
    away_.reset();
    guide_.reset();
    stats_.reset();
    piles_.clear();
    if (nid_.cbSize) Shell_NotifyIconW(NIM_DELETE, &nid_);
    if (main_) DestroyWindow(main_);
    if (icon_) DestroyIcon(icon_);
    if (trayIcon_) DestroyIcon(trayIcon_);
    instance_ = nullptr;
}

int App::Run() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = MainProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kMainWindowClass;
    RegisterClassW(&wc);
    // A hidden (never shown) top-level window: tray callbacks, menus, deferred work.
    main_ = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"Sideck", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                            wc.hInstance, nullptr);
    taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");
    // Explorer tells shell-hook windows when an app flashes its taskbar button (new message…).
    // It's pushed to us; nothing is polled.
    shellHookMsg_ = RegisterWindowMessageW(L"SHELLHOOK");
    RegisterShellHookWindow(main_);
    icon_ = MakeAppIcon(GetSystemMetrics(SM_CXSMICON) * 2);
    trayIcon_ = MakeAppIcon(GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForSystem()));
    Log("run: main window %p", main_);
    AddTrayIcon();
    Log("run: tray icon added");
    {
        // Registered only to hear when a full-screen app opens or closes; it takes no screen space.
        APPBARDATA abd{sizeof(abd)};
        abd.hWnd = main_;
        abd.uCallbackMessage = WM_APP_APPBAR;
        appBar_ = SHAppBarMessage(ABM_NEW, &abd) != 0;
    }
    // 설정 · 사용법: reads the settings as they are, and applies what was changed there.
    guide_ = std::make_unique<GuideWindow>(
        [this] {
            AppSettings s;
            s.autostart = AutostartEnabled();
            s.shown = !uiHidden_;
            s.marks = marks_ != nullptr;
            s.rest = restApps_;
            s.browserSleep = browserSleep_;
            s.contextLog = context::Enabled();
            s.askNext = askNext_;
            s.browserLinks = (int)links_.size();
            s.interrupt = !FlagExists(L"interrupt.off");
            s.theme = FlagExists(L"theme.dark") ? 2 : FlagExists(L"theme.light") ? 1 : 0;
            s.organizer = organizer_ != nullptr;
            Organizer::Place p = organizer_ ? organizer_->place() : LoadOrganizerPlace();
            s.right = p.right;
            s.monitor = OrganizerDisplay(p);
            s.slide = p.slide;
            s.memoDir = MemoDir();
            s.roundBullets = MemoRoundBullets();
            return s;
        },
        [this](const AppSettings& s) {
            if (s.autostart != AutostartEnabled()) {
                SetAutostart(s.autostart);
                SetFlag(L"autostart.off", !s.autostart);  // remember the user's choice across launches
            }
            if (s.shown == uiHidden_) SetUiHidden(!s.shown);
            if (s.marks != (marks_ != nullptr)) {
                SetMarks(s.marks);
                SetFlag(L"marks.off", !s.marks);
            }
            if (s.rest != restApps_) {
                restApps_ = s.rest;
                SetFlag(L"rest.off", !s.rest);
                UpdateBackground();
            }
            if (s.contextLog != context::Enabled()) {
                if (!s.contextLog) EndFocusSpan();
                context::SetEnabled(s.contextLog);
            }
            if (s.askNext != askNext_) {
                askNext_ = s.askNext;
                SetFlag(L"asknext.off", !s.askNext);
            }
            if (s.browserSleep != browserSleep_) {
                browserSleep_ = s.browserSleep;
                SetFlag(L"browser.nosleep", !s.browserSleep);
            }
            if (s.interrupt != !FlagExists(L"interrupt.off")) {
                SetFlag(L"interrupt.off", !s.interrupt);
                SetInterruptKey(s.interrupt);
            }
            if (s.theme != (FlagExists(L"theme.dark") ? 2 : FlagExists(L"theme.light") ? 1 : 0)) {
                SetFlag(L"theme.light", s.theme == 1);
                SetFlag(L"theme.dark", s.theme == 2);
                OnThemeChanged();
            }
            if (s.roundBullets != MemoRoundBullets()) {
                SetMemoRoundBullets(s.roundBullets);
                SetFlag(L"bullets.dash", !s.roundBullets);
            }
            if (s.organizer != (organizer_ != nullptr)) {
                SetOrganizer(s.organizer);
                SetFlag(L"organizer.off", !s.organizer);
            }
            Organizer::Place place = organizer_ ? organizer_->place() : LoadOrganizerPlace();
            bool moved = place.right != s.right || OrganizerDisplay(place) != s.monitor;
            if (!moved && place.slide == s.slide) return;
            place.right = s.right;
            place.monitor = s.monitor;
            place.slide = s.slide;
            SaveOrganizerPlace(place);
            if (!organizer_) return;
            if (moved) {
                organizer_ = std::make_unique<Organizer>(*this, place);  // rebuilt on the other edge
                if (uiHidden_ || OrganizerOnFullscreen()) organizer_->SetVisible(false);
                organizer_->Refresh();
            } else {
                organizer_->SetSlide(s.slide);
            }
        });

    browserSleep_ = !FlagExists(L"browser.nosleep");
    askNext_ = !FlagExists(L"asknext.off");
    context::Prune();
    RegisterBrowserHost();

    // Start with Windows unless the user turned it off; refresh the path (the exe may have moved
    // with an update).
    if (!FlagExists(L"autostart.off") && !UsingTestDataDir()) SetAutostart(true);

    startedMs_ = NowMs();
    // After a reboot, apps reopen their windows with the old titles: those go back into their piles.
    // A plain restart of this app is no reason to pull in a "홈" or "새 탭" window the user opens.
    afterBoot_ = GetTickCount64() < 30ull * 60 * 1000 || UsingTestDataDir();
    activity::Append(activity::Kind::Start);
    restApps_ = !FlagExists(L"rest.off");  // before the restored piles put anything away
    int recovered = RestoreSavedPiles();
    Log("run: %zu piles restored, %d leftover windows recovered", piles_.size(), recovered);
    if (!FlagExists(L"organizer.off")) SetOrganizer(true);
    if (!FlagExists(L"marks.off")) SetMarks(true);
    SetMemoRoundBullets(!FlagExists(L"bullets.dash"));
    if (!FlagExists(L"interrupt.off")) SetInterruptKey(true);
    // Earlier versions registered windowpiles:// for the unboxing page's hand-off; that is gone, so is the key.
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\windowpiles");

    drag_ = std::make_unique<DragWatcher>(*this);
    // Member windows closing or showing themselves. Out-of-context: no injection.
    objectHook_ = SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_SHOW, nullptr, OnObjectEvent, 0, 0,
                                  WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    // A folded window made the foreground one by its app (OnHiddenActivated). Rare: one event per focus change.
    foregroundHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, OnObjectEvent, 0, 0,
                                      WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    SetTimer(main_, kTimerIdle, 10000, nullptr);
    // Resume from sleep / unlock: re-check the piles (event-driven, no polling).
    WTSRegisterSessionNotification(main_, NOTIFY_FOR_THIS_SESSION);
    SaveJournalNow();  // also tells a waiting watchdog (relaunch after a crash) that we are up
    UpdateReclaim();

    if (recovered > 0)
        Notify(L"창을 되찾았어요", L"지난번에 숨겨져 있던 창 " + std::to_wstring(recovered) + L"개를 다시 보이게 했어요.");
    if (!FlagExists(L"firstrun.done")) {
        ShowGuide();
        SetFlag(L"firstrun.done", true);
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

// ---------------------------------------------------------------------------------------------
// Persistence
// ---------------------------------------------------------------------------------------------

int App::RestoreSavedPiles() {
    std::vector<SavedPile> saved;
    bool loaded = LoadPileState(saved);
    Log("restore: piles.json %s, %zu piles", loaded ? "loaded" : "missing/unreadable", saved.size());
    // What the last run left hidden, read before this run writes its own journal over it.
    Journal lastRun;
    std::string journalErr;
    bool haveLastRun = ReadJournal(lastRun, journalErr);
    if (haveLastRun && !lastRun.clean) ResetBackgroundApps(lastRun);  // before anything steps back again
    // Pile ids stay the same across restarts (the activity log refers to them).
    for (const SavedPile& sp : saved) nextId_ = std::max(nextId_, sp.id + 1);
    std::vector<uint64_t> claimed;
    for (const SavedPile& sp : saved) {
        auto p = std::make_unique<Pile>();
        p->id = sp.id > 0 && !FindPile(sp.id) ? sp.id : nextId_++;
        p->name = sp.name;
        p->customName = sp.customName;
        p->color = sp.color;
        p->docked = sp.docked;
        p->dockOrder = sp.dockOrder;
        p->pos = sp.pos;
        p->missing = sp.missing;
        p->files = sp.files;
        p->ctx = sp.ctx;
        for (const SavedMember& sm : sp.members) {
            JournalEntry e;
            e.hwnd = sm.hwnd;
            e.pid = sm.pid;
            e.createTime = sm.createTime;
            e.className = sm.className;
            if (!ValidateIdentity(e).empty()) {
                // The window is gone (app closed, or the PC restarted): remember it in the list.
                p->missing.push_back({sm.exePath, FriendlyAppName(FileName(sm.exePath)), sm.title, sm.launch, sm.aumid});
                p->missing.back().tabs = sm.tabs;
                continue;
            }
            Member m;
            m.hwnd = (HWND)(uintptr_t)sm.hwnd;
            m.pid = sm.pid;
            m.createTime = sm.createTime;
            m.className = sm.className;
            m.exePath = sm.exePath;
            m.launch = sm.launch;
            m.aumid = sm.aumid;
            m.tabs = sm.tabs;
            m.title = WindowTitle(m.hwnd);
            m.placement = sm.wp;
            m.placement.length = sizeof(WINDOWPLACEMENT);
            m.stamp = sm.stamp;
            nextStamp_ = std::max(nextStamp_, sm.stamp + 1);
            m.hidden = !IsWindowVisible(m.hwnd);  // previews for the cards in front: Refresh below
            claimed.push_back(sm.hwnd);
            p->members.push_back(std::move(m));
        }
        TrimMissing(*p);
        if (p->Empty()) continue;
        p->folded = sp.folded || p->members.empty();
        p->view = std::make_unique<PileWindow>(*p, *this);
        piles_.push_back(std::move(p));
    }

    // After an app restart/update the windows of folded piles are visible again: put them all back
    // in one go — one capture for the previews in front, journal once, no per-pile animation.
    double t0 = NowMs();
    std::vector<HWND> toFold, shoot;
    for (auto& p : piles_)
        if (p->folded)
            for (auto& m : p->members)
                if (!m.hidden && IsWindowVisible(m.hwnd)) {
                    toFold.push_back(m.hwnd);
                    if (p->ShowsPreview(m)) shoot.push_back(m.hwnd);
                }
    if (!toFold.empty()) {
        UINT dpi = GetDpiForSystem();
        std::vector<Image> shots = snapshots_.Capture(shoot, Scale(Pile::kPreviewW, dpi));
        for (size_t i = 0; i < shoot.size(); ++i)
            if (!shots[i].empty()) PileOf(shoot[i])->Find(shoot[i])->snapshot = std::move(shots[i]);
        double t1 = NowMs();
        for (HWND h : toFold) {
            Member* m = PileOf(h)->Find(h);
            GetWindowRect(h, &m->lastRect);
            m->hidden = true;
            m->hiddenAt = GetTickCount();
            m->attention = false;
            m->unread = ParseUnread(WindowTitle(h)).count;
        }
        SaveJournalNow();  // journal before hiding
        for (HWND h : toFold) ShowWindowAsync(h, SW_HIDE);
        SetTimer(main_, kTimerVerify, 500, nullptr);
        Log("restore: %zu windows put away again (previews %.0f ms, total %.0f ms)", toFold.size(), t1 - t0,
            NowMs() - t0);
    }
    for (auto& p : piles_) Refresh(*p);

    // Anything the last run hid that no pile claims (e.g. both processes were killed): show it.
    int recovered = 0;
    if (haveLastRun && !lastRun.clean) {
        Journal rest;
        for (auto& e : lastRun.entries)
            if (std::find(claimed.begin(), claimed.end(), e.hwnd) == claimed.end()) rest.entries.push_back(e);
        recovered = RecoverFromJournal(rest, nullptr);
    }
    PersistNow();
    return recovered;
}

void App::PersistSoon() {
    if (stateFrozen_ || !main_) return;
    SetTimer(main_, kTimerPersist, 400, nullptr);  // coalesce bursts of changes into one write
}

void App::PersistNow(bool background) {
    if (main_) KillTimer(main_, kTimerPersist);
    if (stateFrozen_) return;
    std::vector<SavedPile> out;
    for (auto& p : piles_) {
        SavedPile sp;
        sp.id = p->id;
        sp.name = p->name;
        sp.customName = p->customName;
        sp.color = p->color;
        sp.docked = p->docked;
        sp.dockOrder = p->dockOrder;
        sp.pos = p->pos;
        sp.folded = p->folded;
        sp.missing = p->missing;
        sp.files = p->files;
        sp.ctx = p->ctx;
        for (auto& m : p->members) {
            SavedMember sm;
            sm.hwnd = (uint64_t)(uintptr_t)m.hwnd;
            sm.pid = m.pid;
            sm.createTime = m.createTime;
            sm.className = m.className;
            sm.exePath = m.exePath;
            sm.launch = m.launch;
            sm.aumid = m.aumid;
            sm.tabs = m.tabs;
            sm.title = IsWindow(m.hwnd) ? WindowTitle(m.hwnd) : m.title;
            sm.wp = m.placement;
            sm.hidden = m.hidden;
            sm.stamp = m.stamp;
            sp.members.push_back(sm);
        }
        out.push_back(std::move(sp));
    }
    SavePileState(out, background);
}

void App::AddMissing(Pile& pile, const Member& m) {
    pile.missing.push_back({m.exePath, FriendlyAppName(FileName(m.exePath)), m.title, m.launch, m.aumid});
    pile.missing.back().tabs = m.tabs;
    TrimMissing(pile);
}

void App::ClaimMissing(Pile& pile, const Member& m) {
    // The same app's window came back into this pile: drop one matching "reopen" entry,
    // preferring the one with the same title.
    std::wstring exe = m.exePath.empty() ? std::wstring() : AppKey(m.exePath);  // a Store app stays itself across updates
    auto sameExe = [&](const MissingWindow& w) { return !exe.empty() && AppKey(w.exePath) == exe; };
    auto it = std::find_if(pile.missing.begin(), pile.missing.end(),
                           [&](const MissingWindow& w) { return sameExe(w) && w.title == m.title; });
    if (it == pile.missing.end()) it = std::find_if(pile.missing.begin(), pile.missing.end(), sameExe);
    if (it != pile.missing.end()) pile.missing.erase(it);
}

bool App::AutostartEnabled() {
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) ==
           ERROR_SUCCESS;
}

void App::SetAutostart(bool on) {
    if (on) {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --autostart";
        RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, REG_SZ, cmd.c_str(),
                        (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue);
    }
}

// ---------------------------------------------------------------------------------------------
// Eligibility and drag callbacks
// ---------------------------------------------------------------------------------------------

bool App::CanPile(HWND h) {
    if (!IsWindow(h) || !IsWindowVisible(h) || GetAncestor(h, GA_ROOT) != h) return false;
    if (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return false;
    HWND owner = GetWindow(h, GW_OWNER);
    if (owner && IsWindowVisible(owner)) return false;  // dialogs belong to their main window
    if (IsShellWindow(h)) return false;
    BOOL cloaked = FALSE;
    DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    if (cloaked) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId()) return false;
    if (IsHigherIntegrity(pid)) return false;  // e.g. apps running as administrator
    return true;
}

std::wstring App::PileNameOf(HWND hwnd) {
    Pile* p = PileOf(hwnd);
    return p ? p->name : std::wstring();
}

void App::OnDragTargetsShown(HWND) {
    if (frame_) frame_->SetDropMode(true);  // the top tab grows into a "drop here to add" target
    // Working in an open pile, a window picked up may well be for another pile: the drawer comes out with
    // its cards, ready to take it.
    if (frame_ && organizer_ && !OrganizerPiles().empty()) organizer_->OpenForAdd();
}

void App::OnDragHover(HWND, POINT cursor) {
    if (organizer_) organizer_->DragOver(cursor, true);  // near the bookmark the tray opens: its cards take it too
    Pile* over = PileAt(cursor);
    for (auto& p : piles_) p->view->SetHot(p.get() == over && !p->active);
    if (frame_) frame_->SetHot(over && over->active);
}

void App::OnDragEnd() {
    if (organizer_) organizer_->DragEnd();
    for (auto& p : piles_) p->view->SetHot(false);
    if (frame_) frame_->SetDropMode(false);
}

void App::TakeOut(HWND hwnd, const WINDOWPLACEMENT& before) {
    Pile* p = PileOf(hwnd);
    if (!p) return;
    auto& ms = p->members;
    ms.erase(std::remove_if(ms.begin(), ms.end(), [&](const Member& m) { return m.hwnd == hwnd; }), ms.end());
    RestoreWindow(hwnd, before, false);  // the window stays open, back where it was before the drag
    if (p->members.empty() && p->active) {
        p->active = false;
        p->folded = true;
        frame_.reset();
        ShowCard(*p);
    }
    if (p->Empty()) RemovePile(*p);
    else Refresh(*p);
    SaveJournal();
}

void App::OnDragDrop(HWND hwnd, const WINDOWPLACEMENT& before, POINT cursor, DropZone zone) {
    if (zone == DropZone::RemoveFromPile) {
        if (Pile* from = PileOf(hwnd)) {
            PileShape shape = ShapeOf(*from);
            std::wstring name = from->name;
            TakeOut(hwnd, before);
            ShowUndoToast(L"'" + name + L"' 더미에서 창을 뺐어요", cursor, [this, hwnd, shape] { UndoTakeOut(hwnd, shape); });
        }
        return;
    }
    // Over the organizer's messenger dock: its app is kept there; the window goes back where it was.
    if (zone == DropZone::None && organizer_ && organizer_->DropWindowOnDock(hwnd, cursor)) {
        Log("drop: window's app kept in the messenger dock");
        RestoreWindow(hwnd, before, false);
        return;
    }
    bool canPile = CanPile(hwnd);
    bool onBar = zone == DropZone::NewPile;
    Pile* target = onBar ? nullptr : PileAt(cursor);
    Log("drop: zone=%d can=%d cursor=%ld,%ld target=%d frame=%d", (int)zone, canPile, cursor.x, cursor.y,
        target ? target->id : -1, frame_ ? 1 : 0);
    if (!canPile) return;
    if (!onBar && !target) return;  // an ordinary window move
    Pile* owner = PileOf(hwnd);
    if (owner && owner == target) {
        // Dropped back onto its own pile: put it back where it was / away again.
        Member* m = owner->Find(hwnd);
        m->placement = before;
        if (owner->folded) HideMembers(*owner, {hwnd}, false);
        else RestoreWindow(hwnd, before, false);
        return;
    }
    std::unique_ptr<PileShape> ownerShape;  // where it was before, for 되돌리기
    if (owner) ownerShape = std::make_unique<PileShape>(ShapeOf(*owner));
    if (owner) {
        auto& ms = owner->members;
        ms.erase(std::remove_if(ms.begin(), ms.end(), [&](const Member& m) { return m.hwnd == hwnd; }), ms.end());
        if (owner->Empty()) RemovePile(*owner);
        else Refresh(*owner);
    }
    if (!target) target = &CreatePile(cursor);

    AddMember(*target, hwnd, before);  // comes back to where it was before the drag, not to the drop spot

    int targetId = target->id;
    if (target->folded) {
        HideMembers(*target, {hwnd}, false);
    } else {
        RestoreWindow(hwnd, before, false);  // joins the open pile, stays visible
        Refresh(*target);
        SaveJournal();
    }
    if (Pile* t = FindPile(targetId)) {
        std::shared_ptr<PileShape> from(ownerShape.release());
        ShowUndoToast(L"창을 '" + t->name + L"'에 넣었어요", cursor, [this, hwnd, before, targetId, from] {
            UndoDrop(hwnd, before, targetId, from.get());
        });
    }
}

// ---------------------------------------------------------------------------------------------
// Pile callbacks
// ---------------------------------------------------------------------------------------------

void App::OnPileClick(Pile& pile) {
    if (!pile.folded && !pile.members.empty()) {
        Fold(pile, true);
        return;
    }
    int id = pile.id;
    if (!pile.members.empty()) Activate(pile);
    // Opening also reopens the apps whose windows were closed (after the unfold, which may add some).
    if (Pile* p = FindPile(id)) {
        if (p->members.empty() && p->folded) {  // only "reopen" entries: their windows will stay open
            p->folded = false;
            Refresh(*p);
        }
        RelaunchMissing(*p);
        OpenPileFiles(*p);
    }
}

void App::OnPileDragging(Pile& pile) {
    POINT c;
    GetCursorPos(&c);
    if (!organizer_) return;
    // Over the open tray the organizer shows it at slot size; this card is not seen meanwhile.
    pile.view->SetStandIn(organizer_->DragOver(c, false, &pile));
    // The tray opening as a drop target must not cover the card being carried.
    SetWindowPos(pile.view->hwnd(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void App::OnPileMoved(Pile& pile) {
    // Put down on the organizer's bookmark or open tray: it goes into the organizer.
    if (organizer_) {
        POINT c;
        GetCursorPos(&c);
        bool dock = organizer_->IsDropTarget(c) && !organizer_->Full();  // a full tray: it stays where it was let go
        // Docked while the tray is still out, so it goes into the slot under the pointer (the one it was shown
        // settled into), not the first empty one.
        if (dock) Dock(pile, true, &c);
        organizer_->DragEnd();
        pile.view->SetStandIn(false);
        if (dock) return;
    }
    // The card the user just put down is the top one now (piles_ is the stacking order, bottom first).
    auto it = std::find_if(piles_.begin(), piles_.end(), [&](const auto& p) { return p.get() == &pile; });
    if (it != piles_.end()) std::rotate(it, it + 1, piles_.end());
    PersistSoon();
}

void App::ShowCard(Pile& pile) {
    if (uiHidden_) {  // "숨기기": every card stays away until "항상 위로"
        pile.view->SetVisible(false);
        return;
    }
    if (pile.docked && organizer_) {  // lives in the organizer: no card on the desktop
        pile.view->SetVisible(false);
        organizer_->Refresh();
        return;
    }
    if (OnFullscreen(pile.view->CardRect())) {  // a full-screen app on its display: back when it leaves
        pile.view->SetVisible(false);
        return;
    }
    // Back in its own layer: right under the nearest visible card above it, not on top of everything.
    HWND above = HWND_TOPMOST;
    auto it = std::find_if(piles_.begin(), piles_.end(), [&](const auto& p) { return p.get() == &pile; });
    for (auto up = it == piles_.end() ? it : it + 1; up != piles_.end(); ++up)
        if ((*up)->view->visible()) {
            above = (*up)->view->hwnd();
            break;
        }
    pile.view->SetVisible(true, above);
}

void App::OnMissingClick(Pile& pile, int index) {
    if (index < 0 || index >= (int)pile.missing.size()) return;
    MissingWindow& w = pile.missing[index];
    if (w.exePath.empty() || Lower(FileName(w.exePath)) == L"applicationframehost.exe") return;
    w.launched = true;
    LaunchIntoPile(pile, w);
}

void App::RelaunchMissing(Pile& pile) {
    std::vector<std::wstring> launched;
    for (MissingWindow& w : pile.missing) {
        std::wstring exe = Lower(w.exePath);
        // Store apps run inside ApplicationFrameHost: launching that opens nothing.
        if (w.launched || exe.empty() || Lower(FileName(exe)) == L"applicationframehost.exe") continue;
        w.launched = true;
        // Each browser window is its own start (a new window each); other apps once per command, since
        // starting most apps twice just brings the same window forward.
        std::wstring key = Lower(w.aumid + L"|" + (w.launch.empty() ? exe : w.launch));
        if (!IsBrowser(exe) && std::find(launched.begin(), launched.end(), key) != launched.end()) continue;
        launched.push_back(key);
        LaunchIntoPile(pile, w);
    }
}

void App::LaunchIntoPile(Pile& pile, const MissingWindow& w) {
    // Starts that window again the way it was remembered (its document, folder, browser profile; a Store
    // app by its id). Its next window joins this pile and takes the entry off the list (TryReclaim).
    // A browser window whose tabs the extension remembered: a new window with those tabs, unless the browser isn't
    // running and will restore its last session when it starts (that brings back every window, history and all).
    if (!w.tabs.empty() && IsChromiumBrowser(w.exePath)) {
        LaunchInfo info{w.launch, w.aumid};
        bool sessionWill = !BrowserRunning(w.exePath) && BrowserStartupSetting(w.exePath, info) != BrowserStartup::Other;
        if (!sessionWill && LaunchBrowserTabs(w.exePath, info, w.tabs)) {
            JoinNextWindow(pile, w.exePath);
            return;
        }
    }
    if (RestoreBrowserWindows(w)) return;
    if (!LaunchWindow(w.exePath, {w.launch, w.aumid})) {
        Notify(L"앱을 열지 못했어요", w.appName + L"을(를) 다시 시작할 수 없었어요. 직접 열어서 더미에 넣어 주세요.");
        return;
    }
    JoinNextWindow(pile, w.exePath);
    // An app with a single window that is already running (new Outlook) only brings that window forward:
    // if no new window joins shortly, its window that is in no pile goes into this one (AdoptLaunched).
    if (!IsBrowser(w.exePath)) {  // a browser always opens a new window: never take the one being used
        adoptPending_.push_back({pile.id, AppKey(w.exePath)});
        SetTimer(main_, kTimerAdopt, 2500, nullptr);
    }
}

bool App::RestoreBrowserWindows(const MissingWindow& w) {
    // A browser window keeps its tabs only in the browser: a new window would be an empty one. The browser's
    // last session has them all; restored, each window comes back with its old title and goes back into the
    // pile missing that title (TryReclaim), whichever pile that is. Windows of no pile just stay open.
    if (!IsChromiumBrowser(w.exePath)) return false;
    LaunchInfo info{w.launch, w.aumid};
    std::wstring key = BrowserProfileKey(w.exePath, info);
    double now = NowMs();
    // Clicked again: after the hint, or once the session had its time to come in, it wasn't in there — a new
    // window then (as before). Right after a restore started, its windows are still on their way.
    auto done = browserRestored_.find(key);
    if (done != browserRestored_.end()) {
        bool hinted = done->second < 0;
        if (!hinted && now - done->second < 30 * 1000) return true;
        browserRestored_.erase(done);
        return false;
    }
    browserRestored_[key] = now;
    restoreUntil_ = now + 5 * 60 * 1000;
    for (auto& p : piles_)  // the other windows of that profile come with the session: no new window for them
        for (MissingWindow& m : p->missing)
            if (IsChromiumBrowser(m.exePath) && BrowserProfileKey(m.exePath, {m.launch, m.aumid}) == key) m.launched = true;
    UpdateReclaim();
    if (!BrowserRunning(w.exePath)) {
        if (RestoreBrowserSession(w.exePath, info)) return true;
        browserRestored_.erase(key);
        return false;
    }
    // Already running: only the browser can reopen what it closed (Ctrl+Shift+T reopens its last closed
    // windows, all of the session after a restart). Clicking the window again opens a new, empty one.
    browserRestored_[key] = -now;  // hinted
    std::wstring app = FriendlyAppName(FileName(w.exePath));
    Notify(app + L"에서 Ctrl+Shift+T를 눌러 주세요",
           L"닫히기 전 창이 탭까지 그대로 다시 열리고 원래 더미로 돌아가요. 빈 새 창이 필요하면 한 번 더 누르세요.");
    return true;
}

void App::CheckBrowserStartup(const Pile& pile) {
    for (const Member& m : pile.members) {
        if (!IsChromiumBrowser(m.exePath)) continue;
        LaunchInfo info{m.launch, m.aumid};
        std::wstring key = BrowserProfileKey(m.exePath, info);
        if (!startupChecked_.insert(key).second) continue;
        if (BrowserStartupSetting(m.exePath, info) != BrowserStartup::Other) continue;
        Log("browser: %s does not restore its windows on startup", Utf8(FileName(m.exePath)).c_str());
        std::wstring app = FriendlyAppName(FileName(m.exePath)), exe = m.exePath;
        Notify(L"재시작하면 더미 속 " + app + L" 창이 사라져요",
               L"지금 " + app + L" 설정은 시작할 때 새 탭만 열어요. 이 알림을 눌러 '시작 시' → '중단한 위치에서 계속하기'를 골라 주세요.",
               [exe, info] { OpenBrowserStartupSettings(exe, info); });
        return;  // one note at a time
    }
}

void App::AdoptLaunched() {
    KillTimer(main_, kTimerAdopt);
    std::vector<std::pair<int, std::wstring>> pending;
    pending.swap(adoptPending_);
    for (const auto& [pileId, key] : pending) {
        // Already taken care of: a new window of that app joined (its launch entry is used up).
        auto entry = std::find_if(launchJoin_.begin(), launchJoin_.end(),
                                  [&](const auto& e) { return e.first == key && e.second == pileId; });
        Pile* pile = FindPile(pileId);
        if (entry == launchJoin_.end() || !pile) continue;
        struct Ctx {
            App* app;
            const std::wstring* key;
            HWND found = nullptr;
            DWORD pid = 0;
            std::wstring exe;
        } ctx{this, &key};
        EnumWindows([](HWND h, LPARAM lp) -> BOOL {
            auto* c = (Ctx*)lp;
            if (!IsWindowVisible(h) || c->app->PileOf(h) || WindowTitle(h).empty()) return TRUE;
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            std::wstring exe = ProcessExePath(pid);
            if (exe.empty() || AppKey(exe) != *c->key || !c->app->CanPile(h)) return TRUE;
            c->found = h, c->pid = pid, c->exe = exe;
            return FALSE;  // the front-most such window
        }, (LPARAM)&ctx);
        if (!ctx.found) continue;
        launchJoin_.erase(entry);
        Member m;
        m.hwnd = ctx.found;
        m.pid = ctx.pid;
        m.createTime = ProcessCreateTime(ctx.pid);
        m.className = WindowClass(ctx.found);
        m.exePath = ctx.exe;
        m.title = WindowTitle(ctx.found);
        RememberLaunch(m);
        GetWindowPlacement(ctx.found, &m.placement);
        ClaimMissing(*pile, m);
        pile->members.push_back(std::move(m));
        Log("relaunch: took the running window of an app started from pile %d", pileId);
        if (pile->folded) HideMembers(*pile, {ctx.found}, false, false);
        else {
            Refresh(*pile);
            SaveJournal();
        }
    }
}

void App::RememberLaunch(Member& m) {
    LaunchInfo info = CaptureLaunch(m.hwnd, m.pid, m.exePath);
    if (!info.command.empty()) m.launch = info.command;  // keep what was known if this read gets nothing
    if (!info.aumid.empty()) m.aumid = info.aumid;
}

void App::JoinNextWindow(Pile& pile, const std::wstring& exePath) {
    launchJoin_.emplace(AppKey(exePath), pile.id);  // one entry per start: two windows started, two join
    launchJoinUntil_ = NowMs() + 60 * 1000;  // ponytail: fixed wait, slow apps starting later aren't joined
    UpdateReclaim();
}

void App::OnFilesDropped(Pile& pile, const std::vector<std::wstring>& paths) {
    // Kept as paths: the files stay where they are, the pile only remembers them.
    int added = 0;
    for (const std::wstring& path : paths) {
        if (path.empty() || std::any_of(pile.files.begin(), pile.files.end(),
                                        [&](const std::wstring& f) { return Lower(f) == Lower(path); }))
            continue;
        pile.files.push_back(path);
        ++added;
    }
    if (!added) return;
    Refresh(pile);
    if (pile.active && frame_) UpdateFrame();
    PersistSoon();
}

void App::OnFileClick(Pile& pile, int index) {
    if (index < 0 || index >= (int)pile.files.size()) return;
    const std::wstring path = pile.files[index];
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        Notify(L"파일을 찾을 수 없어요", L"옮겨졌거나 지워졌어요: " + path);
        return;
    }
    OpenPileFile(pile, path);
}

void App::OnFileRemove(Pile& pile, int index) {
    if (index < 0 || index >= (int)pile.files.size()) return;
    pile.files.erase(pile.files.begin() + index);
    if (pile.Empty()) {
        RemovePile(pile);
    } else {
        Refresh(pile);
    }
    PersistSoon();
}

void App::OpenPileFiles(Pile& pile) {
    for (const std::wstring& path : std::vector<std::wstring>(pile.files)) {
        DWORD attr = GetFileAttributesW(path.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) continue;  // shown as "찾을 수 없음" on the card
        // Already open in the pile: a member window whose title names it (Explorer shows the folder
        // name, most apps the file name without its extension). Opening it again would duplicate it.
        std::wstring stem = Lower(FileName(path));
        if (!(attr & FILE_ATTRIBUTE_DIRECTORY) && stem.rfind(L'.') != std::wstring::npos) stem.resize(stem.rfind(L'.'));
        bool open = !stem.empty() && std::any_of(pile.members.begin(), pile.members.end(), [&](const Member& m) {
            return Lower(WindowTitle(m.hwnd)).find(stem) != std::wstring::npos;
        });
        if (!open) OpenPileFile(pile, path);
    }
}

void App::OpenPileFile(Pile& pile, const std::wstring& path) {
    // The app that will show it (Explorer for a folder): its next window joins this pile.
    std::wstring exe;
    if (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_DIRECTORY) {
        wchar_t win[MAX_PATH] = {};
        GetWindowsDirectoryW(win, MAX_PATH);
        exe = std::wstring(win) + L"\\explorer.exe";
    } else {
        wchar_t buf[MAX_PATH] = {};
        DWORD n = MAX_PATH;
        if (SUCCEEDED(AssocQueryStringW(ASSOCF_INIT_IGNOREUNKNOWN, ASSOCSTR_EXECUTABLE, path.c_str(), L"open", buf, &n)))
            exe = buf;
    }
    ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (!exe.empty()) JoinNextWindow(pile, exe);
}

void App::OnPileMenu(Pile& pile, POINT pt) {
    int hidden = 0;
    for (auto& p : piles_) hidden += p->HiddenCount();
    std::vector<MenuItem> items;
    if (!pile.members.empty()) items.push_back({kMenuToggle, pile.folded ? L"펼치기" : L"접기", L"클릭"});
    items.push_back({kMenuStyle, L"이름·색 바꾸기…"});
    items.push_back({kMenuNext, pile.ctx.next.empty() ? L"이어서 할 일 적기…" : L"이어서 할 일 고치기…"});
    {
        const wchar_t* st = StatusLabel(StatusOf(pile));
        items.push_back({kMenuStatus, L"상태 바꾸기…", *st ? st : L"없음"});
    }
    if (organizer_) {
        bool full = !pile.docked && organizer_->Full();
        items.push_back({kMenuDock, pile.docked ? L"Sideck에서 빼기" : L"Sideck에 꽂기",
                         full ? std::to_wstring(organizer_->Capacity()) + L"칸이 다 찼어요" : L"", full});
    }
    if (!pile.members.empty()) items.push_back({kMenuDissolve, L"더미 풀기", L"창은 그대로"});
    if (!pile.members.empty())
        items.push_back({kMenuCloseAll, L"다 끝났어요, 창 모두 닫기", L"창 " + std::to_wstring(pile.members.size()) + L"개"});
    if (!pile.missing.empty())
        items.push_back({kMenuClearMissing, L"닫힌 창 목록 지우기", std::to_wstring(pile.missing.size()) + L"개"});
    items.push_back({});
    items.push_back({kMenuRestoreAll, L"모든 창 꺼내기", hidden ? std::to_wstring(hidden) + L"개" : L"", hidden == 0});
    items.push_back({kMenuStats, L"작업 기록", L"오늘 쓴 시간"});
    items.push_back({kMenuHelp, L"사용법"});
    items.push_back({});
    items.push_back({kMenuQuit, L"Sideck 종료", L"창을 모두 꺼내요"});

    int pileId = pile.id;  // the pile may be gone after the menu closes
    UINT id = ShowMenu(items, pt);
    Pile* p = FindPile(pileId);
    switch (id) {
        case kMenuToggle:
            if (p) OnPileClick(*p);
            break;
        case kMenuStyle:
            if (p) EditStyle(*p, pt);
            break;
        case kMenuNext:
            if (p) OnPileNextClick(*p);
            break;
        case kMenuStatus:
            if (p) OnPileStatusClick(*p, pt);
            break;
        case kMenuDissolve:
            if (p) {
                PileShape shape = ShapeOf(*p);
                std::vector<HWND> windows;
                for (auto& m : p->members) windows.push_back(m.hwnd);
                std::wstring name = p->name;
                Dissolve(*p);
                ShowUndoToast(L"'" + name + L"' 더미를 풀었어요", pt,
                              [this, shape, windows] { UndoDissolve(shape, windows); });
            }
            break;
        case kMenuCloseAll:
            if (p) CloseAllWindows(*p, pt);
            break;
        case kMenuDock:
            if (p) Dock(*p, !p->docked);
            break;
        case kMenuClearMissing:
            if (p) {
                p->missing.clear();
                if (p->Empty()) RemovePile(*p);
                else Refresh(*p);
                PersistSoon();
            }
            break;
        case kMenuRestoreAll: RestoreAll(); break;
        case kMenuStats: ShowStats(); break;
        case kMenuHelp: ShowGuide(); break;
        case kMenuQuit: Quit(); break;
    }
}

void App::OnPileRename(Pile& pile) {
    int pileId = pile.id;
    std::wstring before = pile.name;
    bool wasCustom = pile.customName;
    auto preview = [this, pileId](const std::wstring& name) {
        if (Pile* p = FindPile(pileId)) {
            p->name = name;
            p->view->Render();
        }
    };
    std::wstring result;
    bool saved = InlineRename(pile.view->RenameRect(), pile.name, DpiForPoint(pile.pos), preview, result);
    Pile* p = FindPile(pileId);
    if (!p) return;
    if (saved) {
        p->customName = !result.empty();  // an empty name goes back to the automatic one
        if (p->customName) p->name = result;
    } else {
        p->name = before;
        p->customName = wasCustom;
    }
    Refresh(*p);
    PersistSoon();
}

void App::EditStyle(Pile& pile, POINT anchor) {
    int pileId = pile.id;
    PileStyle current{pile.name, pile.color}, result;
    bool wasCustom = pile.customName;
    auto preview = [this, pileId](const PileStyle& s) {
        if (Pile* p = FindPile(pileId)) {
            p->color = s.color;
            if (!s.name.empty()) p->name = s.name;
            p->view->Render();
            if (p->active && frame_) UpdateFrame();
        }
    };
    bool saved = EditPileStyle(current, anchor, preview, result);
    Pile* p = FindPile(pileId);
    if (!p) return;
    if (saved) {
        p->color = result.color;
        p->customName = !result.name.empty();
        if (p->customName) p->name = result.name;
    } else {
        p->color = current.color;
        p->name = current.name;
        p->customName = wasCustom;
    }
    Refresh(*p);
    PersistSoon();
}

// ---------------------------------------------------------------------------------------------
// Pile operations
// ---------------------------------------------------------------------------------------------

Pile* App::PileAt(POINT pt) {
    if (organizer_)
        if (Pile* p = organizer_->PileAtScreen(pt)) return p;  // a card in the open tray
    for (auto it = piles_.rbegin(); it != piles_.rend(); ++it) {
        Pile& p = **it;
        if (p.active) {
            if (frame_ && frame_->HitTab(pt)) return &p;
            continue;
        }
        RECT r = p.view->CardRect();
        if (p.view->visible() && PtInRect(&r, pt)) return &p;
    }
    return nullptr;
}

Pile* App::PileOf(HWND hwnd) {
    for (auto& p : piles_)
        if (p->Find(hwnd)) return p.get();
    return nullptr;
}

Pile* App::FindPile(int id) {
    for (auto& p : piles_)
        if (p->id == id) return p.get();
    return nullptr;
}

Pile* App::ActivePile() {
    for (auto& p : piles_)
        if (p->active) return p.get();
    return nullptr;
}

Pile& App::CreatePile(POINT nearPt) {
    auto p = std::make_unique<Pile>();
    p->id = nextId_++;
    int idx = theme::kNewPileOrder[colorIndex_++ % (sizeof(theme::kNewPileOrder) / sizeof(int))];
    p->color = theme::kPresets[idx].color;
    p->folded = true;
    p->pos = NextSlot(nearPt);
    p->name = L"새 더미";
    p->view = std::make_unique<PileWindow>(*p, *this);
    piles_.push_back(std::move(p));
    return *piles_.back();
}

void App::AddMember(Pile& pile, HWND hwnd, const WINDOWPLACEMENT& placement) {
    Member m;
    m.hwnd = hwnd;
    GetWindowThreadProcessId(hwnd, &m.pid);
    m.createTime = ProcessCreateTime(m.pid);
    m.className = WindowClass(hwnd);
    m.exePath = ProcessExePath(m.pid);
    m.title = WindowTitle(hwnd);
    RememberLaunch(m);
    m.placement = placement;
    ClaimMissing(pile, m);
    pile.members.push_back(std::move(m));
}

std::vector<HWND> App::DeskWindows() {
    std::vector<HWND> out;
    for (HWND h = GetTopWindow(nullptr); h; h = GetWindow(h, GW_HWNDNEXT)) {  // front to back
        RECT r;
        if (!CanPile(h) || IsIconic(h) || PileOf(h) || !GetWindowRect(h, &r) || !HasArea(r)) continue;
        if (UsingTestDataDir() && WindowTitle(h).rfind(L"TW-", 0) != 0) continue;  // tests leave the user's windows be
        out.push_back(h);
    }
    return out;
}

void App::Interrupt() {
    if (quitting_ || stateFrozen_ || (drag_ && drag_->dragging())) return;
    std::vector<HWND> desk = DeskWindows();
    POINT cursor;
    GetCursorPos(&cursor);
    if (Pile* active = ActivePile()) {
        // Something came up: this work, and whatever else is out with it, goes away together.
        int id = active->id;
        for (HWND h : desk) {
            WINDOWPLACEMENT wp{sizeof(wp)};
            GetWindowPlacement(h, &wp);
            AddMember(*active, h, wp);
        }
        Log("interrupt: pile %d folded with %zu more windows", id, desk.size());
        Fold(*active, false, "interrupt");
        interruptedPile_ = id;
        UpdateAway();
        if (Pile* p = FindPile(id); p && !interruptTold_) {
            interruptTold_ = true;
            Notify(L"'" + p->name + L"' 접어 뒀어요",
                   L"끝나면 위쪽 '돌아가기'나 Win+Alt+Space: 그동안 띄운 창은 새 더미로 묶고 '" + p->name + L"'(으)로 돌아와요.");
        }
        return;
    }
    // Done with what came up (or tidying a desk with no pile open): its windows become a pile of their own.
    if (!desk.empty()) {
        Pile& pile = CreatePile(cursor);
        for (HWND h : desk) {
            WINDOWPLACEMENT wp{sizeof(wp)};
            GetWindowPlacement(h, &wp);
            AddMember(pile, h, wp);
        }
        Log("interrupt: %zu windows made pile %d", desk.size(), pile.id);
        Fold(pile);
    }
    Pile* back = FindPile(interruptedPile_);
    interruptedPile_ = 0;
    UpdateAway();
    if (back && back->folded) {
        Log("interrupt: back to pile %d", back->id);
        OnPileClick(*back);
    }
}

void App::UpdateAway() {
    away_.reset();
    if (uiHidden_ || quitting_ || ActivePile()) return;
    if (Pile* p = FindPile(interruptedPile_)) {
        away_ = std::make_unique<WorkFrame>(*p, *this, true);
        if (FrameOnFullscreen(away_.get())) away_->Hide();
    }
}

void App::SetInterruptKey(bool on) {
    if (on == interruptKey_) return;
    if (!on) {
        UnregisterHotKey(main_, kHotkeyInterrupt);
        interruptKey_ = false;
        return;
    }
    interruptKey_ = RegisterHotKey(main_, kHotkeyInterrupt, MOD_WIN | MOD_ALT | MOD_NOREPEAT, VK_SPACE) != FALSE;
    if (!interruptKey_) {
        Log("interrupt: Win+Alt+Space taken (%lu)", GetLastError());
        Notify(L"끼어들기 키를 쓸 수 없어요", L"Win+Alt+Space를 다른 앱이 쓰고 있어요. 트레이 메뉴의 '잠깐 딴 일'은 그대로 쓸 수 있어요.");
    }
}

void App::RemovePile(Pile& pile) {
    if (pile.active) frame_.reset();
    if (pile.id == interruptedPile_) {
        interruptedPile_ = 0;
        away_.reset();
    }
    bool docked = pile.docked;
    piles_.erase(std::remove_if(piles_.begin(), piles_.end(), [&](const auto& p) { return p.get() == &pile; }),
                 piles_.end());
    if (docked && organizer_) organizer_->Refresh();
    SaveJournal();
}

std::wstring App::AutoName(const Pile& pile) const {
    std::wstring first;
    size_t total = pile.members.size() + pile.missing.size();
    if (!pile.members.empty()) first = FriendlyAppName(FileName(pile.members.front().exePath));
    else if (!pile.missing.empty()) first = pile.missing.front().appName;
    else return L"빈 더미";
    if (total <= 1) return first;
    return first + L" 외 " + std::to_wstring(total - 1) + L"개";
}

void App::Refresh(Pile& pile) {
    if (!pile.customName) pile.name = AutoName(pile);
    UpdatePreviews(pile);
    pile.view->Render();
    if (pile.active && frame_) UpdateFrame();
    if (pile.docked && organizer_) organizer_->Refresh();
    UpdateMarks();  // its color may have changed, or which of its windows are out
}

void App::SetMarks(bool on) {
    if (on == (marks_ != nullptr)) return;
    if (on) {
        marks_ = std::make_unique<WindowMarks>();
        UpdateMarks();
    } else {
        marks_.reset();
    }
}

void App::UpdateMarks() {
    // Every window of a pile that is out on the screen (an open pile's, or one its app brought back itself),
    // in that pile's color. Nothing while the app's surfaces are put away (숨기기).
    if (!marks_) return;
    std::vector<WindowMarks::Want> want;
    if (!uiHidden_)
        for (auto& p : piles_)
            for (auto& m : p->members)
                if (!m.hidden && IsWindow(m.hwnd) &&
                    (fullscreen_.empty() || !std::binary_search(fullscreen_.begin(), fullscreen_.end(),
                                                                MonitorFromWindow(m.hwnd, MONITOR_DEFAULTTONEAREST))))
                    want.push_back({m.hwnd, p->color});
    marks_->Set(want);
}

void App::RefreshSoon(Pile& pile) {
    if (std::find(refreshIds_.begin(), refreshIds_.end(), pile.id) == refreshIds_.end()) refreshIds_.push_back(pile.id);
    PostFlush();
}

void App::UpdatePreviews(Pile& pile) {
    // Keep images only for the cards in front; one that just moved to the front without a snapshot
    // gets an icon card (cheap, no capture).
    UINT dpi = DpiForPoint(pile.pos);
    for (auto& m : pile.members) {
        if (!pile.ShowsPreview(m)) {
            if (!m.snapshot.empty()) m.snapshot = Image{};
        } else if (m.snapshot.empty() && IsWindow(m.hwnd)) {
            m.snapshot = MakeIconCard(m.hwnd, Scale(Pile::kPreviewW, dpi), Scale(Pile::kPreviewH, dpi));
        }
    }
}

void App::HideMembers(Pile& pile, const std::vector<HWND>& hwnds, bool readPlacement, bool animate) {
    UINT dpi = DpiForPoint(pile.pos);
    std::vector<HWND> visible, shoot;
    for (HWND h : hwnds) {
        Member* m = pile.Find(h);
        if (!m || m->hidden) continue;
        if (readPlacement) {
            m->placement.length = sizeof(WINDOWPLACEMENT);
            GetWindowPlacement(h, &m->placement);
        }
        visible.push_back(h);
    }
    int pileId = pile.id;
    if (!visible.empty()) {
        // 0) remember how they overlap right now (front-most gets the highest stamp; put away now =
        //    in front of the ones put away earlier), so unfolding restores the same stacking order
        std::vector<HWND> order = FrontToBack(visible);
        for (size_t i = 0; i < order.size(); ++i) pile.Find(order[i])->stamp = nextStamp_ + (order.size() - i);
        nextStamp_ += order.size() + 1;
        for (HWND h : visible)
            if (pile.ShowsPreview(*pile.Find(h))) shoot.push_back(h);
        // 1) previews while the windows are still visible (spec §4.3) — only for the cards in front. Taken off
        //    the UI thread: the windows stay on screen until their images are in (FinishHide) and the app
        //    answers meanwhile. Not while exiting (nothing waits for the result then).
        bool async = !shoot.empty() && !stateFrozen_ && !quitting_;
        if (!async) {
            std::vector<Image> shots = snapshots_.Capture(shoot, Scale(Pile::kPreviewW, dpi));
            for (size_t i = 0; i < shoot.size(); ++i)
                if (!shots[i].empty()) pile.Find(shoot[i])->snapshot = std::move(shots[i]);
        }
        std::vector<RECT> from;
        for (HWND h : visible) {
            Member* m = pile.Find(h);
            m->title = WindowTitle(h);
            RememberLaunch(*m);  // the document, folder or profile it shows now, should its app go away
            if (IsWindowVisible(h) && !IsIconic(h)) {
                GetWindowRect(h, &m->lastRect);
                if (pile.ShowsPreview(*m)) from.push_back(m->lastRect);  // a few ghosts say it all
            }
            m->hidden = true;
            m->hiddenAt = GetTickCount();
            // Unread already shown in the title counts (like an app icon badge); a new flash raises "!".
            m->attention = false;
            m->unread = ParseUnread(m->title).count;
        }
        // 2) journal before hiding (spec §4.4 step 4 → 6)
        SaveJournalNow();
        SleepBrowserTabs(visible);  // browser windows: their other tabs let go of their memory
        if (async) {
            uint64_t token = ++foldSeq_;
            for (HWND h : visible) pendingHide_[h] = token;
            pendingFolds_.push_back({token, pileId, visible, from, readPlacement, animate});
            snapshots_.CaptureAsync(shoot, Scale(Pile::kPreviewW, dpi), main_, WM_APP_CAPTURED, token);
            if (pile.active) {
                pile.active = false;
                frame_.reset();
            }
            pile.folded = true;
            visible.clear();  // hidden in FinishHide
        }
    }
    if (!visible.empty()) {
        std::vector<RECT> from;
        for (HWND h : visible)
            if (Member* m = pile.Find(h); m && HasArea(m->lastRect) && pile.ShowsPreview(*m) && IsWindowVisible(h) &&
                                          !IsIconic(h))
                from.push_back(m->lastRect);
        // 3) hide the originals (async: a hung app can't block us) and gather them into the card
        for (HWND h : visible) {
            ShowWindowAsync(h, SW_HIDE);
            // A window dropped onto the card was carried next to it. Once hidden, move it back to
            // where it was before the drag (queued after the hide, so it never flashes): even if the
            // app is too busy for a full restore later, it reappears in its own place.
            if (!readPlacement) MoveHiddenTo(h, pile.Find(h)->placement);
        }
        if (pile.active) {
            pile.active = false;
            frame_.reset();
        }
        pile.folded = true;
        pile.view->Render();  // computes the card rect at the card's own position
        RECT card = pile.docked && organizer_ ? organizer_->HandleRect() : pile.view->CardRect();
        if (animate) AnimateRects(from, std::vector<RECT>(from.size(), card), pile.color, kAnimMs, true);
        SetTimer(main_, kTimerVerify, 500, nullptr);
    }
    Pile* p = FindPile(pileId);
    if (!p) return;
    if (p->active) frame_.reset();
    p->folded = true;
    p->active = false;
    ShowCard(*p);
    Refresh(*p);
    SaveJournal();
}

void App::FinishHide(SnapshotEngine::Done* result) {
    std::unique_ptr<SnapshotEngine::Done> done(result);
    auto it = std::find_if(pendingFolds_.begin(), pendingFolds_.end(),
                           [&](const PendingFold& f) { return f.token == done->token; });
    if (it == pendingFolds_.end()) return;
    PendingFold f = std::move(*it);
    pendingFolds_.erase(it);
    // Still put away by this fold? (Opened again meanwhile: it stays; folded again: that fold hides it.)
    auto mine = [&](HWND h) -> Member* {
        auto ph = pendingHide_.find(h);
        if (ph == pendingHide_.end() || ph->second != f.token) return nullptr;
        Pile* p = PileOf(h);
        Member* m = p ? p->Find(h) : nullptr;
        return m && m->hidden ? m : nullptr;
    };
    for (size_t i = 0; i < done->windows.size() && i < done->images.size(); ++i)
        if (Member* m = mine(done->windows[i]); m && !done->images[i].empty()) m->snapshot = std::move(done->images[i]);
    std::vector<HWND> hide;
    for (HWND h : f.windows) {
        Member* m = mine(h);
        pendingHide_.erase(h);
        if (!m) continue;
        hide.push_back(h);
        ShowWindowAsync(h, SW_HIDE);
        if (!f.readPlacement) MoveHiddenTo(h, m->placement);  // dropped next to the card: back to its own place
    }
    Pile* p = FindPile(f.pileId);
    if (!p) return;
    Refresh(*p);  // the new previews
    if (!hide.empty()) {
        if (f.animate && p->folded && !f.from.empty()) {
            RECT card = p->docked && organizer_ ? organizer_->HandleRect() : p->view->CardRect();
            AnimateRects(f.from, std::vector<RECT>(f.from.size(), card), p->color, kAnimMs, true);
        }
        SetTimer(main_, kTimerVerify, 500, nullptr);
    }
}

void App::Fold(Pile& pile, bool ask, const char* why) {
    // Worked on (open as the pile being worked on, for a minute or more): a checkpoint, maybe a question.
    double minutes = pile.active && pile.activeSince > 0 ? (NowMs() - pile.activeSince) / 60000 : 0;
    if (minutes >= 1) Checkpoint(pile, why);
    pile.activeSince = 0;
    if (ask && minutes >= 10 && askNext_ && context::Enabled() && !quitting_)
        PostMessageW(main_, WM_APP_ASK_NEXT, (WPARAM)pile.id, 0);
    // Windows still expected from apps this pile opened are not part of it any more once it's put away.
    for (auto it = launchJoin_.begin(); it != launchJoin_.end();)
        it = it->second == pile.id ? launchJoin_.erase(it) : std::next(it);
    std::vector<HWND> all;
    for (auto& m : pile.members) all.push_back(m.hwnd);
    HideMembers(pile, all, true);
    CheckBrowserStartup(pile);  // once per browser profile and run: will a restart bring these windows back?
}

void App::Activate(Pile& pile) {
    int id = pile.id;
    // One pile is "being worked on" at a time: switching tasks puts the previous one away.
    if (Pile* current = ActivePile(); current && current->id != id) Fold(*current);
    if (Pile* p = FindPile(id)) Expand(*p, true);
    if (Pile* p = FindPile(id); p && p->active) {
        p->activeSince = NowMs();
        context::AppendEvent(id, "open");
        ShowResume(*p);
        Refresh(*p);  // its status chip: 진행 중
    }
}

void App::Expand(Pile& pile, bool makeActive) {
    for (auto it = pile.members.begin(); it != pile.members.end();) {
        if (it->hidden && !ValidateIdentity(EntryOf(*it)).empty()) {
            // Closed or replaced meanwhile: never touch another app; offer it for reopening instead.
            AddMissing(pile, *it);
            it = pile.members.erase(it);
            continue;
        }
        ++it;
    }
    if (pile.members.empty()) {
        pile.folded = true;
        Refresh(pile);
        SaveJournal();
        return;
    }
    // Back-most first, as they overlapped when put away: raising them in this order (kTimerToFront)
    // leaves the one that was on top on top again.
    std::vector<Member*> toShow;
    for (Member* m : pile.FrontToBack())
        if (m->hidden) toShow.insert(toShow.begin(), m);
    double t0 = NowMs(), tAnim = t0, tRestore = t0, tFrame = t0;

    if (makeActive) {
        // Spread out of the card, then the card steps aside for the frame + top tab.
        RECT card = pile.docked && organizer_ ? organizer_->HandleRect() : pile.view->CardRect();
        std::vector<RECT> to;
        for (Member* m : toShow) {
            RECT r = RestoreRectOf(*m);
            if (HasArea(r) && pile.ShowsPreview(*m)) to.push_back(r);
        }
        pile.view->SetVisible(false);
        tAnim = NowMs();
        AnimateRects(std::vector<RECT>(to.size(), card), to, pile.color, kAnimMs);
    }
    tRestore = NowMs();

    // Restored front-most first: those are the windows the user sees and reaches for first.
    std::vector<HWND> shown;
    for (auto it = toShow.rbegin(); it != toShow.rend(); ++it) {
        Member* m = *it;
        m->hidden = false;
        m->attention = false;  // the user is looking at it now
        KeepOnScreen(m->placement);
        RestoreWindow(m->hwnd, m->placement, false, stateFrozen_);  // exiting: all at once, bounded wait
        shown.insert(shown.begin(), m->hwnd);
    }
    pile.folded = false;
    pile.active = makeActive;
    tFrame = NowMs();
    if (makeActive) {
        // Restores run asynchronously; raise the windows and refresh the frame's monitors once
        // they have landed.
        toFront_ = shown;
        toFrontWaits_ = 0;
        SetTimer(main_, kTimerToFront, 250, nullptr);
        if (!pile.customName) pile.name = AutoName(pile);
        frame_ = std::make_unique<WorkFrame>(pile, *this);
        // Opening a pile ends any interruption.
        interruptedPile_ = 0;
        away_.reset();
        if (uiHidden_ || FrameOnFullscreen(frame_.get())) frame_->Hide();
        else if (organizer_) organizer_->Raise();  // the frame came up on top of it
    } else {
        ShowCard(pile);
    }
    double tRefresh = NowMs();
    Refresh(pile);
    SaveJournal();
    double end = NowMs();
    if (end - t0 > 400)  // diagnostics: what made opening this pile slow
        Log("expand: %zu windows took %.0f ms (card %.0f, animation %.0f, restores %.0f, frame %.0f, redraw %.0f)",
            toShow.size(), end - t0, tAnim - t0, tRestore - tAnim, tFrame - tRestore, tRefresh - tFrame, end - tRefresh);
}

void App::Dissolve(Pile& pile) {
    int id = pile.id;
    if (pile.HiddenCount() > 0) Expand(pile, false);
    if (Pile* p = FindPile(id)) RemovePile(*p);
}

void App::RestoreAll() {
    frame_.reset();
    away_.reset();
    std::vector<int> ids;
    for (auto& p : piles_) ids.push_back(p->id);
    for (int id : ids) {
        Pile* p = FindPile(id);
        if (!p) continue;
        p->active = false;
        if (p->HiddenCount() > 0) {
            Expand(*p, false);
        } else {
            ShowCard(*p);
            Refresh(*p);
        }
    }
    SaveJournal();
}

// ---------------------------------------------------------------------------------------------
// 창 모두 닫기
// ---------------------------------------------------------------------------------------------

void App::CloseAllWindows(Pile& pile, POINT anchor) {
    CloseAllSpec spec;
    spec.pileName = pile.name;
    spec.color = pile.color;
    std::map<std::wstring, size_t> byApp;  // app key → index in spec.apps
    for (auto& m : pile.members) {
        if (!IsWindow(m.hwnd)) continue;
        std::wstring key = AppKey(m.exePath);
        auto it = byApp.find(key);
        if (it == byApp.end()) {
            CloseAllApp app;
            app.name = FriendlyAppName(FileName(m.exePath));
            DWORD_PTR icon = 0;
            if (SendMessageTimeoutW(m.hwnd, WM_GETICON, ICON_SMALL2, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 100, &icon) && icon)
                app.icon = (HICON)icon;
            if (!app.icon) app.icon = (HICON)GetClassLongPtrW(m.hwnd, GCLP_HICONSM);
            if (!app.icon) app.icon = (HICON)GetClassLongPtrW(m.hwnd, GCLP_HICON);
            it = byApp.emplace(key, spec.apps.size()).first;
            spec.apps.push_back(app);
            if (spec.browser.empty() && IsBrowser(m.exePath)) spec.browser = app.name;
        }
        ++spec.apps[it->second].windows;
        ++spec.total;
    }
    std::stable_sort(spec.apps.begin(), spec.apps.end(),
                     [](const CloseAllApp& a, const CloseAllApp& b) { return a.windows > b.windows; });
    int id = pile.id;
    if (!ConfirmCloseAll(spec, anchor)) return;
    Pile* p = FindPile(id);
    if (!p) return;
    std::vector<HWND> windows;
    for (auto& m : p->members)
        if (IsWindow(m.hwnd)) windows.push_back(m.hwnd);
    Log("close all: pile %d, %zu windows", id, windows.size());
    Dissolve(*p);  // out on the screen first, so a "save changes?" prompt is seen
    closing_.insert(closing_.end(), windows.begin(), windows.end());
    closeWaits_ = 0;
    SetTimer(main_, kTimerCloseAll, 150, nullptr);
}

void App::PostCloses() {
    // Wait (briefly) until the windows are back on screen: an app asked to close while hidden would ask about
    // unsaved work in a prompt nobody sees.
    if (RestoresPending() && ++closeWaits_ < 20) return;
    KillTimer(main_, kTimerCloseAll);
    for (HWND h : closing_)
        if (IsWindow(h)) PostMessageW(h, WM_CLOSE, 0, 0);  // the app's own close: never killed
    SetTimer(main_, kTimerCloseCheck, 4000, nullptr);
}

void App::CheckClosed() {
    KillTimer(main_, kTimerCloseCheck);
    int open = 0;
    for (HWND h : closing_)
        if (IsWindow(h) && IsWindowVisible(h)) ++open;
    closing_.clear();
    if (open)
        Notify(L"창 " + std::to_wstring(open) + L"개가 아직 열려 있어요",
               L"저장할지 묻고 있을 수 있어요. 확인한 뒤 닫아 주세요.");
}

// ---------------------------------------------------------------------------------------------
// 되돌리기
// ---------------------------------------------------------------------------------------------

App::PileShape App::ShapeOf(const Pile& pile) const {
    PileShape s;
    s.id = pile.id;
    s.name = pile.name;
    s.customName = pile.customName;
    s.color = pile.color;
    s.docked = pile.docked;
    s.dockOrder = pile.dockOrder;
    s.folded = pile.folded;
    s.pos = pile.pos;
    s.missing = pile.missing;
    s.files = pile.files;
    s.ctx = pile.ctx;
    return s;
}

Pile& App::Recreate(const PileShape& s) {
    auto p = std::make_unique<Pile>();
    p->id = FindPile(s.id) ? nextId_++ : s.id;
    p->name = s.name;
    p->customName = s.customName;
    p->color = s.color;
    p->docked = s.docked && organizer_ && !organizer_->Full();
    p->dockOrder = s.dockOrder;
    p->folded = true;
    p->pos = s.pos;
    p->missing = s.missing;
    p->files = s.files;
    p->ctx = s.ctx;
    p->view = std::make_unique<PileWindow>(*p, *this);
    piles_.push_back(std::move(p));
    return *piles_.back();
}

void App::UndoDrop(HWND hwnd, const WINDOWPLACEMENT& before, int targetId, const PileShape* owner) {
    Pile* t = PileOf(hwnd);
    if (!IsWindow(hwnd) || !t || t->id != targetId) return;  // moved on meanwhile: leave it
    Log("undo: window out of pile %d", targetId);
    TakeOut(hwnd, before);  // back where it was before the drag, shown
    if (owner) {  // it came from another pile: back into that one
        Pile* o = FindPile(owner->id);
        if (!o) o = &Recreate(*owner);
        AddMember(*o, hwnd, before);
        if (o->folded) HideMembers(*o, {hwnd}, false);
        else Refresh(*o);
    }
    SaveJournal();
    PersistSoon();
}

void App::UndoTakeOut(HWND hwnd, const PileShape& shape) {
    if (!IsWindow(hwnd) || PileOf(hwnd) || !CanPile(hwnd)) return;  // closed, or put in a pile meanwhile
    Log("undo: window back into pile %d", shape.id);
    Pile* p = FindPile(shape.id);
    if (!p) {
        p = &Recreate(shape);
        p->folded = shape.folded;
    }
    WINDOWPLACEMENT wp{sizeof(wp)};
    GetWindowPlacement(hwnd, &wp);
    AddMember(*p, hwnd, wp);
    if (p->folded) {
        HideMembers(*p, {hwnd}, true);
    } else {
        if (!p->active) ShowCard(*p);
        Refresh(*p);
    }
    SaveJournal();
    PersistSoon();
}

void App::UndoDissolve(const PileShape& shape, const std::vector<HWND>& windows) {
    if (FindPile(shape.id)) return;
    std::vector<HWND> back;
    for (HWND h : windows)
        if (IsWindow(h) && !PileOf(h) && CanPile(h)) back.push_back(h);
    if (back.empty() && shape.missing.empty() && shape.files.empty()) return;
    Log("undo: pile %d made again with %zu windows", shape.id, back.size());
    Pile& p = Recreate(shape);
    int id = p.id;
    for (HWND h : back) {
        WINDOWPLACEMENT wp{sizeof(wp)};
        GetWindowPlacement(h, &wp);
        AddMember(p, h, wp);
    }
    if (shape.folded && !back.empty()) {
        HideMembers(p, back, true);
    } else if (Pile* q = FindPile(id)) {
        q->folded = back.empty();
        ShowCard(*q);
        Refresh(*q);
    }
    SaveJournal();
    PersistSoon();
}

// ---------------------------------------------------------------------------------------------
// Full-screen apps
// ---------------------------------------------------------------------------------------------

void App::CheckFullscreen() {
    // Front to back: the front-most window of each display decides. One that covers the whole display (not
    // just maximized, not the desktop) is a full-screen app. Small always-on-top windows over it (a widget, a
    // picture-in-picture video) and click-through overlays don't count either way.
    std::vector<HMONITOR> found, decided;
    DWORD self = GetCurrentProcessId();
    for (HWND h = GetTopWindow(nullptr); h; h = GetWindow(h, GW_HWNDNEXT)) {
        if (!IsWindowVisible(h) || IsIconic(h)) continue;
        LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
        if (ex & (WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE)) continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == self) continue;
        BOOL cloaked = FALSE;
        DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        if (cloaked) continue;
        RECT r;
        if (!GetWindowRect(h, &r) || r.right - r.left < 64 || r.bottom - r.top < 64) continue;
        HMONITOR mon = MonitorFromRect(&r, MONITOR_DEFAULTTONULL);
        if (!mon || std::find(decided.begin(), decided.end(), mon) != decided.end()) continue;
        MONITORINFO mi{sizeof(mi)};
        if (!GetMonitorInfoW(mon, &mi)) continue;
        const RECT& d = mi.rcMonitor;
        bool covers = r.left <= d.left && r.top <= d.top && r.right >= d.right && r.bottom >= d.bottom;
        if (!covers && (ex & WS_EX_TOPMOST)) continue;
        decided.push_back(mon);
        if (covers && !IsZoomed(h) && !IsShellWindow(h)) found.push_back(mon);
    }
    std::sort(found.begin(), found.end());
    if (found == fullscreen_) return;
    fullscreen_ = found;
    Log("fullscreen: %zu displays", found.size());
    for (auto& p : piles_)
        if (!p->active) ShowCard(*p);
    if (organizer_) {
        bool show = !uiHidden_ && !OrganizerOnFullscreen();
        organizer_->SetVisible(show);
    }
    UpdateFrame();
    if (frame_ && !uiHidden_ && !FrameOnFullscreen(frame_.get()) && organizer_) organizer_->Raise();
    UpdateAway();
    UpdateMarks();
}

bool App::OnFullscreen(const RECT& r) const {
    if (fullscreen_.empty()) return false;
    return std::binary_search(fullscreen_.begin(), fullscreen_.end(), MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST));
}

bool App::OrganizerOnFullscreen() const { return organizer_ && OnFullscreen(organizer_->HandleRect()); }

bool App::FrameOnFullscreen(const WorkFrame* frame) const {
    return frame && !fullscreen_.empty() && frame->OnAnyOf(fullscreen_);
}

void App::VerifyHidden() {
    KillTimer(main_, kTimerVerify);
    int failed = 0;
    for (auto& p : piles_) {
        bool changed = false;
        for (auto& m : p->members)
            if (m.hidden && IsWindow(m.hwnd) && IsWindowVisible(m.hwnd) && !pendingHide_.count(m.hwnd)) {
                m.hidden = false;  // the app refused or re-showed itself: treat as taken out
                changed = true;
                ++failed;
            }
        if (changed) Refresh(*p);
    }
    if (failed) {
        SaveJournal();
        Notify(L"일부 창을 넣지 못했어요", L"창 " + std::to_wstring(failed) + L"개는 숨겨지지 않아 그대로 두었어요.");
    }
}

void App::SaveJournal() {
    // A burst of changes (an app closing 30 hidden windows, "모든 창 꺼내기") ends in one write.
    // Only showing windows is deferred this way; hiding always writes first (SaveJournalNow), so a
    // crash can never leave a window hidden that the journal doesn't know about.
    journalDirty_ = true;
    PostFlush();
}

void App::SaveJournalNow() {
    journalDirty_ = false;
    Journal j;
    j.managerPid = GetCurrentProcessId();
    for (auto& p : piles_)
        for (auto& m : p->members)
            if (m.hidden) j.entries.push_back(EntryOf(m));
    j.clean = j.entries.empty();
    WriteJournal(j);
    PersistSoon();
    UpdateTitleHooks();  // the set of hidden windows may have changed
    UpdateBackground();
    UpdateMarks();       // ... and so the set of windows out on the screen
    TrackActivity();     // which pile is being worked on may have changed
}

void App::PostFlush() {
    if (flushPosted_ || !main_) return;
    flushPosted_ = true;
    PostMessageW(main_, WM_APP_FLUSH, 0, 0);
}

void App::Flush() {
    flushPosted_ = false;
    std::vector<int> ids;
    ids.swap(refreshIds_);
    for (int id : ids)
        if (Pile* p = FindPile(id)) Refresh(*p);
    if (journalDirty_) SaveJournalNow();
}

void App::UpdateBackground() {
    std::vector<DWORD> pids;
    if (restApps_ && !quitting_ && !stateFrozen_)
        for (auto& p : piles_)
            for (auto& m : p->members)
                if (m.hidden) pids.push_back(m.pid);
    background_.Update(pids);
}

void App::UpdateTitleHooks() {
    // One hook per process that owns a hidden window, scoped to that process: Windows only delivers
    // that process's title changes, so the rest of the system costs us nothing.
    std::vector<DWORD> want;
    for (auto& p : piles_)
        for (auto& m : p->members)
            if (m.hidden && std::find(want.begin(), want.end(), m.pid) == want.end()) want.push_back(m.pid);
    for (auto it = titleHooks_.begin(); it != titleHooks_.end();) {
        if (std::find(want.begin(), want.end(), it->first) == want.end()) {
            UnhookWinEvent(it->second);
            it = titleHooks_.erase(it);
        } else {
            ++it;
        }
    }
    for (DWORD pid : want)
        if (!titleHooks_.count(pid))
            if (HWINEVENTHOOK h = SetWinEventHook(EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE, nullptr, OnTitleEvent,
                                                  pid, 0, WINEVENT_OUTOFCONTEXT))
                titleHooks_[pid] = h;
}

void CALLBACK App::OnTitleEvent(HWINEVENTHOOK, DWORD, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD) {
    if (!instance_ || idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd) return;
    Pile* p = instance_->PileOf(hwnd);
    if (!p) return;
    Member* m = p->Find(hwnd);
    if (m && m->hidden) PostMessageW(instance_->main_, WM_APP_TITLE, (WPARAM)hwnd, 0);
}

void App::OnTitleChanged(HWND hwnd) {
    Pile* p = PileOf(hwnd);
    if (!p) return;
    Member* m = p->Find(hwnd);
    if (!m || !m->hidden) return;
    std::wstring title = WindowTitle(hwnd);
    UnreadInfo u = ParseUnread(title);
    bool attention = m->attention || (u.marker && title != m->title);
    if (u.count == m->unread && attention == m->attention) return;
    Log("badge: unread %d -> %d, attention %d (pile %d)", m->unread, u.count, attention, p->id);
    m->unread = u.count;
    m->attention = attention;
    m->title = title;
    p->view->Render();
}

void App::OnAttention(HWND hwnd) {
    Pile* p = PileOf(GetAncestor(hwnd, GA_ROOT));
    if (!p) return;
    Member* m = p->Find(GetAncestor(hwnd, GA_ROOT));
    if (!m || !m->hidden || m->attention) return;
    // Windows flashes a taskbar button when a window may not come to the front (e.g. one we just
    // restored, then folded again). That is not a message from the app.
    if (GetTickCount() - m->hiddenAt < kFlashGraceMs) return;
    Log("badge: flash from a hidden window (pile %d)", p->id);
    m->attention = true;
    p->view->Render();
}

void App::OnMemberGone(HWND hwnd) {
    Pile* p = PileOf(hwnd);
    if (!p) return;
    if (IsWindow(hwnd)) {
        // Out-of-context events are asynchronous: the window may not be fully gone yet. Check again
        // shortly (the idle sweep is the final safety net).
        if (std::find(pendingGone_.begin(), pendingGone_.end(), hwnd) == pendingGone_.end()) pendingGone_.push_back(hwnd);
        SetTimer(main_, kTimerGoneRetry, 150, nullptr);
        return;
    }
    auto& ms = p->members;
    for (auto it = ms.begin(); it != ms.end(); ++it)
        if (it->hwnd == hwnd) {
            // A put-away window that vanished (its app quit or crashed) is kept as "reopen";
            // a window the user closed while it was open simply leaves the pile.
            if (it->hidden) AddMissing(*p, *it);
            ms.erase(it);
            break;
        }
    if (p->Empty()) {
        RemovePile(*p);
        return;
    }
    if (p->members.empty() && p->active) {
        p->active = false;
        p->folded = true;
        frame_.reset();
        ShowCard(*p);
    }
    RefreshSoon(*p);  // an app closing many windows at once: one redraw and one write for all
    SaveJournal();
}

void App::OnMemberShown(HWND hwnd) {
    Pile* p = PileOf(hwnd);
    if (!p) return;
    Member* m = p->Find(hwnd);
    if (!m->hidden || !IsWindowVisible(hwnd) || pendingHide_.count(hwnd)) return;  // (still on screen until its preview is in)
    m->hidden = false;  // the app brought itself back (e.g. a messenger): respect that
    m->attention = false;
    double now = NowMs();
    for (auto it = shownByApp_.begin(); it != shownByApp_.end();)
        it = now - it->second > 10000 ? shownByApp_.erase(it) : std::next(it);
    shownByApp_[hwnd] = now;
    // A browser showed it for a link from another app, and the link's tab is already in a window of its own:
    // this one goes back into its pile.
    if (auto r = rehide_.find(hwnd); r != rehide_.end() && now - r->second.at < 5000 && r->second.detached && p->folded &&
                                     !p->active) {
        rehide_.erase(r);
        HideMembers(*p, {hwnd}, false, false);
        return;
    }
    Refresh(*p);
    SaveJournal();
}

void App::OnHiddenActivated(HWND hwnd) {
    // A Chromium browser asked to open profile X (profile picker, profile menu, a profile's shortcut while its
    // window is the last one used) brings that profile's window forward instead of opening one. When that
    // window is folded away in a pile it stays hidden, and nothing seems to happen. Open a new window of the
    // same profile instead: the folded one stays in its pile, the new one is free like any other window.
    Pile* p = PileOf(hwnd);
    if (!p) return;
    Member* m = p->Find(hwnd);
    // Shown meanwhile (a link opened in it: the browser shows it itself, OnMemberShown), or focus moved on.
    if (!m || !m->hidden || IsWindowVisible(hwnd) || GetForegroundWindow() != hwnd) return;
    if (!IsBrowser(m->exePath) || Lower(m->launch).find(L"--app") != std::wstring::npos) return;  // an installed web app: its only window
    if (hwnd == newWindowFor_ && NowMs() - newWindowAt_ < 3000) return;  // never a chain of windows
    newWindowFor_ = hwnd;
    newWindowAt_ = NowMs();
    Log("browser: a folded window was brought forward; opening a new window of its profile instead");
    LaunchWindow(m->exePath, {m->launch, m->aumid});  // --new-window, same --profile-directory
}

void CALLBACK App::OnObjectEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD) {
    if (!instance_ || idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd) return;
    if (event == EVENT_SYSTEM_FOREGROUND) {
        PostMessageW(instance_->main_, WM_APP_FULLSCREEN, 0, 0);
        PostMessageW(instance_->main_, WM_APP_FOREGROUND, (WPARAM)hwnd, 0);
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (instance_->background_.Has(pid)) PostMessageW(instance_->main_, WM_APP_BACKGROUND, 0, 0);
        if (!IsWindowVisible(hwnd) && instance_->PileOf(hwnd))
            PostMessageW(instance_->main_, WM_APP_HIDDEN_FRONT, (WPARAM)hwnd, 0);
        else if (instance_->marks_ && instance_->marks_->Has(hwnd)) {
            instance_->marks_->Place(hwnd);  // came to the front: its mark with it
            instance_->marks_->PlaceAllSoon();  // ... and once more when the app is done raising it
        }
        return;
    }
    // Cheap filters; the real work is deferred so it never runs in the middle of another operation.
    if (instance_->PileOf(hwnd)) {
        if (event == EVENT_OBJECT_NAMECHANGE) return;
        PostMessageW(instance_->main_, event == EVENT_OBJECT_DESTROY ? WM_APP_MEMBER_GONE : WM_APP_MEMBER_SHOWN,
                     (WPARAM)hwnd, 0);
        return;
    }
    if (instance_->reclaimActive_ && (event == EVENT_OBJECT_SHOW || event == EVENT_OBJECT_NAMECHANGE) &&
        GetAncestor(hwnd, GA_ROOT) == hwnd)
        PostMessageW(instance_->main_, WM_APP_RECLAIM, (WPARAM)hwnd, event == EVENT_OBJECT_SHOW);
}

// ---------------------------------------------------------------------------------------------
// Shell integration
// ---------------------------------------------------------------------------------------------

POINT App::NextSlot(POINT nearPt) {
    RECT work = WorkAreaForPoint(nearPt);
    UINT dpi = DpiForPoint(nearPt);
    SIZE win = PileWindow::WindowSize(dpi);
    int m = Scale(12, dpi), edge = Scale(6, dpi) - m;  // card 6px from the edge; the shadow hangs over
    int stepX = win.cx - m, stepY = win.cy - m;
    for (int x = work.right - win.cx - edge; x >= work.left - m; x -= stepX) {
        for (int y = work.top + edge; y + win.cy <= work.bottom + m; y += stepY) {
            RECT cand{x + m, y + m, x + win.cx - m, y + win.cy - m};
            bool free = true;
            for (auto& p : piles_) {
                RECT r = p->view->CardRect(), tmp;
                if (IntersectRect(&tmp, &r, &cand)) free = false;
            }
            if (free) return {x, y};
        }
    }
    return {work.right - win.cx - edge, work.top + edge};
}

void App::AddTrayIcon() {
    nid_ = {};
    nid_.cbSize = sizeof(nid_);
    nid_.hWnd = main_;
    nid_.uID = kTrayId;
    nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    nid_.uCallbackMessage = WM_APP_TRAY;
    nid_.hIcon = trayIcon_ ? trayIcon_ : icon_;
    CopyTrunc(nid_.szTip, ARRAYSIZE(nid_.szTip), L"Sideck · 누르면 사용법");
    Shell_NotifyIconW(NIM_ADD, &nid_);
    nid_.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid_);
}

void App::Notify(const std::wstring& title, const std::wstring& text, std::function<void()> onClick) {
    noteClick_ = std::move(onClick);
    NOTIFYICONDATAW n = nid_;
    n.uFlags = NIF_INFO;
    n.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON;
    n.hBalloonIcon = icon_;
    CopyTrunc(n.szInfoTitle, ARRAYSIZE(n.szInfoTitle), title);
    CopyTrunc(n.szInfo, ARRAYSIZE(n.szInfo), text);
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

void App::ShowGuide() { guide_->Show(GuideWindow::Tab::Usage); }

void App::ShowSettings() { guide_->Show(GuideWindow::Tab::Settings); }

void App::ShowTrayMenu() {
    POINT pt;
    GetCursorPos(&pt);
    int hidden = 0;
    for (auto& p : piles_) hidden += p->HiddenCount();
    std::vector<MenuItem> items = {
        {kMenuInterrupt, ActivePile() || !interruptedPile_ ? L"잠깐 딴 일" : L"딴 일 끝 · 돌아가기", L"Win+Alt+Space"},
        {},
        {kMenuOnTop, L"항상 위로", uiHidden_ ? L"기본값" : L"✓"},
        {kMenuHideUi, L"숨기기", uiHidden_ ? L"✓" : L"카드·Sideck 잠시 치우기"},
        {},
        {kMenuRestoreAll, L"모든 창 꺼내기", hidden ? std::to_wstring(hidden) + L"개" : L"", hidden == 0},
        {kMenuStats, L"작업 기록", L"오늘 쓴 시간"},
        {kMenuHelp, L"설정 · 사용법"},
        {},
        {kMenuQuit, L"Sideck 종료", L"창을 모두 꺼내요"},
    };
    UINT id = ShowMenu(items, pt);
    if (id == kMenuOnTop || id == kMenuHideUi) SetUiHidden(id == kMenuHideUi);
    else if (id == kMenuInterrupt) Interrupt();
    else if (id == kMenuRestoreAll) RestoreAll();
    else if (id == kMenuStats) ShowStats();
    else if (id == kMenuHelp) ShowSettings();
    else if (id == kMenuQuit) Quit();
}

void App::UpdateFrame() {
    if (!frame_ || uiHidden_) return;
    if (FrameOnFullscreen(frame_.get())) {  // a full-screen app on one of its displays: out of its way
        frame_->Hide();
        return;
    }
    frame_->Update();
    if (organizer_) organizer_->Raise();  // the frame puts itself on top: the organizer goes back above it
}

void App::SetUiHidden(bool hide) {
    if (hide == uiHidden_) return;
    uiHidden_ = hide;
    Log("ui: %s", hide ? "hidden" : "shown");
    if (organizer_) organizer_->SetVisible(!hide && !OrganizerOnFullscreen());
    if (frame_) {
        if (hide) frame_->Hide();
        else UpdateFrame();
    }
    UpdateAway();
    for (auto& p : piles_)
        if (hide) p->view->SetVisible(false);
        else if (!p->active) ShowCard(*p);
    if (!hide && organizer_) organizer_->Raise();
    UpdateMarks();
}

void App::SetOrganizer(bool on) {
    if (on == (organizer_ != nullptr)) return;
    if (on) {
        organizer_ = std::make_unique<Organizer>(*this, LoadOrganizerPlace());
        displaysKey_ = DisplaysKey();
        if (uiHidden_ || OrganizerOnFullscreen()) organizer_->SetVisible(false);
        for (auto& p : piles_)
            if (p->docked) p->view->SetVisible(false);
        organizer_->Refresh();
        return;
    }
    // Turned off: every pile in it comes back to the desktop as a card.
    organizer_.reset();
    for (auto& p : piles_)
        if (p->docked) {
            p->docked = false;
            if (!p->active) ShowCard(*p);
        }
    PersistSoon();
}

void App::Dock(Pile& pile, bool on, const POINT* at) {
    if (!organizer_ || pile.docked == on || (on && organizer_->Full())) return;
    if (on) {
        // Into the empty slot it was let go over, or the first empty one, as you'd put it on a real tray. Found
        // before it counts as kept there: it still holds the slot it was taken from, which would look taken.
        pile.dockOrder = organizer_->FreeSlot(at);
        pile.docked = true;
        pile.view->SetVisible(false);
    } else {
        pile.docked = false;
        // Out of the tray: the card lands where it was let go, or just inside the bookmark.
        RECT h = organizer_->HandleRect();
        UINT dpi = DpiForPoint({h.left, h.top});
        SIZE win = PileWindow::WindowSize(dpi);
        POINT p = at ? *at
                     : POINT{organizer_->place().right ? h.left - win.cx / 2 - Scale(24, dpi) : h.right + win.cx / 2 + Scale(24, dpi),
                             (h.top + h.bottom) / 2};
        pile.pos = {p.x - win.cx / 2, p.y - Scale(28, dpi)};
        if (!pile.active) ShowCard(pile);  // an open pile shows its card again once it's folded
    }
    organizer_->Refresh();
    PersistSoon();
}

std::vector<Pile*> App::OrganizerPiles() {
    std::vector<Pile*> out;
    for (auto& p : piles_)
        if (p->docked) out.push_back(p.get());
    std::stable_sort(out.begin(), out.end(), [](Pile* a, Pile* b) { return a->dockOrder < b->dockOrder; });
    return out;
}

void App::OnOrganizerFilesDropped(Pile& pile, const std::vector<std::wstring>& paths) { OnFilesDropped(pile, paths); }

void App::OnOrganizerReorder(const std::vector<int>& pileIds) {
    for (size_t i = 0; i < pileIds.size(); ++i)
        if (Pile* p = FindPile(pileIds[i])) p->dockOrder = (int)i;
    if (organizer_) organizer_->Refresh();
    PersistSoon();
}

void App::OnOrganizerOpen(Pile& pile) { OnPileClick(pile); }

void App::OnOrganizerCarryOut(Pile& pile, double fx, double fy) {
    POINT c;
    GetCursorPos(&c);
    Dock(pile, false, &c);  // the card appears under the pointer…
    if (!pile.view->visible()) return;
    // … held where it was grabbed in the tray, so it neither jumps nor trails behind the pointer …
    RECT cr = pile.view->CardRect();
    pile.pos.x += c.x - (cr.left + (int)(fx * (cr.right - cr.left)));
    pile.pos.y += c.y - (cr.top + (int)(fy * (cr.bottom - cr.top)));
    SetWindowPos(pile.view->hwnd(), nullptr, pile.pos.x, pile.pos.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    pile.view->BeginCarry();  // … and follows it until it's let go
}

void App::OnOrganizerMoved() {
    if (organizer_) SaveOrganizerPlace(organizer_->place());
}

void App::OnOrganizerMenu(Pile* pile, POINT pt) {
    if (pile) {
        OnPileMenu(*pile, pt);
        return;
    }
    if (!organizer_) return;
    // Quick things here; side, slide and the rest are in 설정 · 사용법.
    std::vector<MenuItem> items = {
        {kMenuMemoFolder, L"메모 폴더 열기", L".txt 파일"},
        {kMenuHelp, L"Sideck 설정…", L"위치 · 패널 · 메모"},
        {},
        {kMenuOrganizer, L"가장자리 패널 끄기", L"카드는 바탕화면으로"},
    };
    UINT id = ShowMenu(items, pt);
    if (id == kMenuMemoFolder) ShellExecuteW(nullptr, L"open", MemoDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    else if (id == kMenuHelp) ShowSettings();
    else if (id == kMenuOrganizer) {
        SetOrganizer(false);
        SetFlag(L"organizer.off", true);
    }
}

void App::Quit() {
    if (quitting_) return;
    PauseActivity(L"exit");
    quitting_ = true;
    background_.ReleaseAll();
    CloseAllMemoWindows();  // writes what was typed since the last autosave
    // Remember the piles exactly as they are (folded stays folded) for the next start/update,
    // then bring every window back so nothing stays hidden while the app is not running.
    PersistNow();
    stateFrozen_ = true;
    RestoreAll();
    if (!WaitForRestores(3000)) ShowStillHidden();  // bounded: a frozen app can't keep us alive
    frame_.reset();
    away_.reset();
    piles_.clear();
    Journal j;
    j.managerPid = GetCurrentProcessId();
    j.clean = true;
    WriteJournal(j);  // the watchdog sees a clean exit and does nothing
    PostQuitMessage(0);
}

void App::EndSessionNow() {
    Log("end session: frozen=%d", stateFrozen_);
    background_.ReleaseAll();
    PauseActivity(L"exit");
    CloseAllMemoWindows();
    // Logoff, shutdown, restart or an installer closing us (Restart Manager). The piles were saved
    // in WM_QUERYENDSESSION and every window was handed back; finish within Windows' time limit and
    // skip any cleanup that talks to other processes (Explorer may already be gone or frozen).
    if (!stateFrozen_) {  // WM_QUERYENDSESSION never came: do its work now
        PersistNow();
        stateFrozen_ = true;
        RestoreAll();
    }
    if (!WaitForRestores(2000)) ShowStillHidden();
    Journal j;
    j.managerPid = GetCurrentProcessId();
    j.clean = true;
    WriteJournal(j);
    ExitProcess(0);
}

void App::ShowStillHidden() {
    // A restore still stuck on a frozen app dies with our process. A posted show request does not:
    // the app handles it as soon as it runs again, so no window is ever left hidden.
    for (auto& p : piles_)
        for (auto& m : p->members)
            if (IsWindow(m.hwnd) && !IsWindowVisible(m.hwnd)) ShowWindowAsync(m.hwnd, SW_SHOWNA);
}

void App::Revalidate() {
    std::vector<HWND> dead;
    for (auto& p : piles_)
        for (auto& m : p->members)
            if (!IsWindow(m.hwnd)) dead.push_back(m.hwnd);
    for (HWND h : dead) OnMemberGone(h);
    for (auto& p : piles_) p->view->Render();
    if (frame_) UpdateFrame();
    if (marks_) marks_->PlaceAllSoon();  // windows moved to other displays / DPI
    // A display plugged in, unplugged or rearranged: the organizer goes back to its own display when that
    // one is there, else to the primary (it keeps remembering its own).
    std::wstring key = DisplaysKey();
    bool changed = key != displaysKey_;
    displaysKey_ = key;
    if (changed && organizer_) {
        organizer_ = std::make_unique<Organizer>(*this, organizer_->place());
        if (uiHidden_ || OrganizerOnFullscreen()) organizer_->SetVisible(false);
        organizer_->Refresh();
    }
}

void App::OnThemeChanged() {
    if (GetEnvironmentVariableW(L"WINDOWPILES_THEME", nullptr, 0)) return;  // pinned (main.cpp)
    if (!theme::ApplyTheme(PrefersDark())) return;
    Log("theme: %s", theme::IsDark() ? "dark" : "light");
    for (auto& p : piles_) p->view->Render();
    UpdateFrame();
    if (organizer_) {  // built again, as after a display change: every part of it drawn in the new colors
        organizer_ = std::make_unique<Organizer>(*this, organizer_->place());
        if (uiHidden_ || OrganizerOnFullscreen()) organizer_->SetVisible(false);
        organizer_->Refresh();
    }
    RestyleMemoWindows();
    // The app's ordinary windows (설정 · 사용법, memos, 작업 기록): their DWM border and a repaint.
    EnumThreadWindows(GetCurrentThreadId(), [](HWND h, LPARAM) -> BOOL {
        if (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_LAYERED) return TRUE;  // drawn by their owners above
        COLORREF border = theme::kBorder;
        DwmSetWindowAttribute(h, 34, &border, sizeof(border));  // DWMWA_BORDER_COLOR
        RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
        return TRUE;
    }, 0);
}

void App::DisplaysChanging() {
    SetTimer(main_, kTimerRevalidate, 300, nullptr);  // pushed back by every change of a burst
    settleTicks_ = kDisplaySettleTicks;
    SetTimer(main_, kTimerDisplaySettle, 1000, nullptr);
}

// Displays come back one by one after sleep and Windows may still be moving them (and our windows) after its
// last message: for a few seconds, look again. A cheap look (the display list and the open pile's frame,
// nothing redrawn) unless the displays changed since the last full re-check.
void App::DisplaySettleTick() {
    if (--settleTicks_ <= 0) KillTimer(main_, kTimerDisplaySettle);
    if (DisplaysKey() != displaysKey_) Revalidate();
    else if (frame_) UpdateFrame();  // re-reads its displays; also puts back an edge Windows moved
}

void App::UpdateReclaim() {
    bool anyMissing = false;
    for (auto& p : piles_) anyMissing |= !p->missing.empty();
    if (NowMs() >= launchJoinUntil_) launchJoin_.clear();
    bool want = (anyMissing && ((afterBoot_ && NowMs() - startedMs_ < kReclaimWindowMs) || NowMs() < restoreUntil_)) ||
                !launchJoin_.empty();
    if (want == reclaimActive_) return;
    reclaimActive_ = want;
    if (want) {
        // Apps often show a window first and set its real title a moment later (a browser loading
        // its tabs), so also listen to title changes — but only during this short window.
        nameHook_ = SetWinEventHook(EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE, nullptr, OnObjectEvent, 0, 0,
                                    WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    } else if (nameHook_) {
        UnhookWinEvent(nameHook_);
        nameHook_ = nullptr;
        reclaimExe_.clear();
        untitledShown_.clear();
    }
}

void App::TryReclaim(HWND hwnd, bool justShown) {
    // Runs for title changes all over the system while reclaiming, so the cheap checks go first and
    // the process lookups (cached per process) only for windows that could match.
    if (!reclaimActive_ || !IsWindow(hwnd) || !IsWindowVisible(hwnd) || PileOf(hwnd)) return;
    std::wstring title = WindowTitle(hwnd);
    auto untitled = std::find(untitledShown_.begin(), untitledShown_.end(), hwnd);
    if (title.empty()) {
        // Many apps show a window first and title it a moment later: that title change is still "new".
        if (justShown && untitled == untitledShown_.end()) untitledShown_.push_back(hwnd);
        return;
    }
    if (untitled != untitledShown_.end()) {
        untitledShown_.erase(untitled);
        justShown = true;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    auto cached = reclaimExe_.find(pid);
    if (cached == reclaimExe_.end()) cached = reclaimExe_.emplace(pid, ProcessExePath(pid)).first;
    const std::wstring exe = cached->second.empty() ? std::wstring() : AppKey(cached->second);
    if (exe.empty()) return;
    // Same app, same window title as before the reboot: it belongs in that pile.
    Pile* target = nullptr;
    if ((afterBoot_ && NowMs() - startedMs_ < kReclaimWindowMs) || NowMs() < restoreUntil_)  // or a browser's session
        for (auto& p : piles_)
            if (std::any_of(p->missing.begin(), p->missing.end(),
                            [&](const MissingWindow& w) { return w.title == title && AppKey(w.exePath) == exe; })) {
                target = p.get();
                break;
            }
    // Or a new window of an app this pile just opened (a file, a folder, a closed app): only a window
    // that appears (not an existing one getting a new title, e.g. a folder opened as an Explorer tab),
    // and only while that pile is open. Folding it or opening another pile cancels this (Fold).
    auto join = launchJoin_.find(exe);
    if (!target && join != launchJoin_.end() && justShown) {
        Pile* p = FindPile(join->second);
        if (p && !p->folded) target = p;
    }
    if (!target || !CanPile(hwnd)) return;
    if (join != launchJoin_.end() && join->second == target->id) launchJoin_.erase(join);  // one window per launch
    Member m;
    m.hwnd = hwnd;
    m.pid = pid;
    m.createTime = ProcessCreateTime(pid);
    m.className = WindowClass(hwnd);
    m.exePath = cached->second;
    m.title = title;
    RememberLaunch(m);
    GetWindowPlacement(hwnd, &m.placement);
    ClaimMissing(*target, m);  // the same-title entry if there is one, else one of the same app
    target->members.push_back(std::move(m));
    ++reclaimed_;
    SetTimer(main_, kTimerReclaimNote, 2500, nullptr);  // one note for a burst of windows
    // A browser restoring its session opens many windows at once: put them away together.
    reclaimPending_.push_back(hwnd);
    SetTimer(main_, kTimerReclaimFold, 500, nullptr);
    UpdateReclaim();
}

void App::FoldReclaimed() {
    KillTimer(main_, kTimerReclaimFold);
    std::vector<HWND> pending;
    pending.swap(reclaimPending_);
    for (auto& p : piles_) {
        std::vector<HWND> mine;
        for (HWND h : pending)
            if (p->Find(h)) mine.push_back(h);
        if (mine.empty()) continue;
        if (p->folded) HideMembers(*p, mine, false, false);  // no animation: nobody asked for this
        else {
            Refresh(*p);
            SaveJournal();
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Activity log
// ---------------------------------------------------------------------------------------------

void App::TrackActivity() {
    if (stateFrozen_ || quitting_) return;
    Pile* active = ActivePile();
    int id = active ? active->id : 0;
    if (id == trackedPile_) return;
    if (active) {
        activity::Append(activity::Kind::Open, id, active->color, active->name);
        idlePaused_ = activityPaused_ = false;  // opening a pile: the user is clearly here
    } else {
        activity::Append(activity::Kind::Close, trackedPile_);
    }
    trackedPile_ = id;
    if (id) SetTimer(main_, kTimerActivity, 60 * 1000, nullptr);
    else KillTimer(main_, kTimerActivity);
}

void App::CheckIdle() {
    if (!trackedPile_ || activityPaused_) return;
    LASTINPUTINFO li{sizeof(li)};
    if (!GetLastInputInfo(&li)) return;
    DWORD idleMs = GetTickCount() - li.dwTime;
    uint64_t lastInput = activity::NowUtc() - (uint64_t)idleMs * 10000;
    // Away for a while counts from the last key press / mouse move, back from the latest one.
    if (!idlePaused_ && idleMs >= kIdleMs) {
        activity::Append(activity::Kind::Pause, 0, 0, L"idle", lastInput);
        idlePaused_ = true;
    } else if (idlePaused_ && idleMs < kIdleMs) {
        activity::Append(activity::Kind::Resume, 0, 0, {}, lastInput);
        idlePaused_ = false;
    }
}

void App::PauseActivity(const wchar_t* reason) {
    if (!trackedPile_ || activityPaused_) return;
    CheckIdle();  // an idle stretch before a lock or sleep ends at the last input, not now
    if (!idlePaused_) activity::Append(activity::Kind::Pause, 0, 0, reason);
    activityPaused_ = true;
}

void App::ResumeActivity() {
    if (!activityPaused_) return;
    activityPaused_ = idlePaused_ = false;
    if (trackedPile_) activity::Append(activity::Kind::Resume);
}

void App::SetActivityEnabled(bool on) {
    if (!on) {
        if (trackedPile_ && !activityPaused_ && !idlePaused_) activity::Append(activity::Kind::Pause, 0, 0, L"off");
        activity::SetEnabled(false);
        return;
    }
    activity::SetEnabled(true);
    activity::Append(activity::Kind::Start);  // start over from what is open right now
    trackedPile_ = 0;
    idlePaused_ = activityPaused_ = false;
    TrackActivity();
}

void App::ShowStats() {
    if (!stats_)
        stats_ = std::make_unique<StatsWindow>(
            [this](int id, std::wstring& name, COLORREF& color) {
                Pile* p = FindPile(id);
                if (!p) return false;
                name = p->name;
                color = p->color;
                return true;
            },
            [this](bool on) { SetActivityEnabled(on); });
    stats_->Show();
}

LRESULT CALLBACK App::MainProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (instance_ && instance_->main_ == h) return instance_->HandleMain(msg, wp, lp);
    return DefWindowProcW(h, msg, wp, lp);
}

LRESULT App::HandleMain(UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == taskbarCreatedMsg_ && taskbarCreatedMsg_) {  // Explorer restarted
        AddTrayIcon();
        RegisterShellHookWindow(main_);
        return 0;
    }
    if (msg == shellHookMsg_ && shellHookMsg_) {
        if (wp == (HSHELL_REDRAW | HSHELL_HIGHBIT)) OnAttention((HWND)lp);  // HSHELL_FLASH
        return 0;
    }
    switch (msg) {
        case WM_APP_TRAY:
            switch (LOWORD(lp)) {
                case WM_CONTEXTMENU:
                case WM_RBUTTONUP: ShowTrayMenu(); break;
                case NIN_SELECT:
                case NIN_KEYSELECT:
                case WM_LBUTTONUP: ShowGuide(); break;
                case NIN_BALLOONUSERCLICK:
                    if (auto click = std::move(noteClick_)) {
                        noteClick_ = nullptr;
                        click();
                    }
                    break;
            }
            return 0;
        case WM_APP_SHOW_GUIDE: ShowGuide(); return 0;
        case WM_APP_SHOW_STATS: ShowStats(); return 0;
        case WM_APP_MEMBER_GONE: OnMemberGone((HWND)wp); return 0;
        case WM_APP_MEMBER_SHOWN:
            OnMemberShown((HWND)wp);
            if (marks_) marks_->Place((HWND)wp);  // a window of an open pile done restoring: its mark comes up
            return 0;
        case WM_APP_RECLAIM: TryReclaim((HWND)wp, lp != 0); return 0;
        case WM_APP_HIDDEN_FRONT:
            // A moment later: a browser opening a link in that window shows it right after activating it.
            hiddenFront_ = (HWND)wp;
            SetTimer(main_, kTimerHiddenFront, 200, nullptr);
            return 0;
        case WM_APP_TITLE: OnTitleChanged((HWND)wp); return 0;
        case WM_APP_FLUSH: Flush(); return 0;
        case WM_APP_BACKGROUND: UpdateBackground(); return 0;
        case WM_APP_APPBAR:
            if (wp == ABN_FULLSCREENAPP) SetTimer(main_, kTimerFullscreen, 150, nullptr);
            return 0;
        case WM_APP_FULLSCREEN: SetTimer(main_, kTimerFullscreen, 150, nullptr); return 0;
        case WM_APP_CAPTURED: FinishHide((SnapshotEngine::Done*)lp); return 0;
        case WM_APP_FOREGROUND: OnForeground((HWND)wp); return 0;
        case WM_APP_ASK_NEXT: AskNext((int)wp); return 0;
        case WM_COPYDATA: {  // the browser extension, through WindowPilesHost.exe (app/browser_protocol.h)
            auto* cds = (const COPYDATASTRUCT*)lp;
            if (!cds || (cds->dwData & browser::kTagMask) != browser::kTag) return FALSE;
            std::string data(cds->lpData ? (const char*)cds->lpData : "", cds->lpData ? cds->cbData : 0);
            ReplyMessage(TRUE);  // the host goes on; we may answer it (a message of our own) right away
            OnBrowserData((HWND)wp, cds->dwData, data);
            return TRUE;
        }
        case WM_HOTKEY:
            if (wp == kHotkeyInterrupt) Interrupt();
            return 0;
        case WM_TIMER:
            if (wp == kTimerVerify) VerifyHidden();
            else if (wp == kTimerIdle) {
                snapshots_.ReleaseIfIdle(30000);
                // Safety net for missed destroy events: drop members whose window no longer exists.
                std::vector<HWND> dead;
                for (auto& p : piles_)
                    for (auto& m : p->members)
                        if (!IsWindow(m.hwnd)) dead.push_back(m.hwnd);
                for (HWND h : dead) OnMemberGone(h);
                UpdateBackground();  // a window of theirs out again, sound started, an app exited
                UpdateReclaim();  // ends the after-restart window when its time is up
            } else if (wp == kTimerToFront) {
                // A window shown by a late restore would land on top: wait (briefly) until they're in.
                if (RestoresPending() && ++toFrontWaits_ < 20) {
                    SetTimer(main_, kTimerToFront, 100, nullptr);
                    return 0;
                }
                KillTimer(main_, kTimerToFront);
                toFrontWaits_ = 0;
                // Front-most to the top, then each one right behind the one in front of it. Every app
                // handles its own (asynchronous) move, in any order, and the chain still comes out right.
                HWND above = HWND_TOP;
                for (auto it = toFront_.rbegin(); it != toFront_.rend(); ++it)
                    if (IsWindow(*it)) {
                        SetWindowPos(*it, above, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
                        above = *it;
                    }
                // We received the click moments ago, so the foreground lock allows this. Best effort.
                if (!toFront_.empty() && IsWindow(toFront_.back()) && !IsIconic(toFront_.back()))
                    SetForegroundWindow(toFront_.back());
                toFront_.clear();
                if (frame_) UpdateFrame();  // monitors of the now-visible windows
                if (marks_) marks_->PlaceAllSoon();  // restacked: each mark back right above its window
            } else if (wp == kTimerReclaimNote) {
                KillTimer(main_, kTimerReclaimNote);
                if (reclaimed_ > 0)
                    Notify(L"더미를 다시 묶었어요", L"다시 열린 창 " + std::to_wstring(reclaimed_) + L"개를 원래 더미로 돌려놨어요.");
                reclaimed_ = 0;
            } else if (wp == kTimerReclaimFold) FoldReclaimed();
            else if (wp == kTimerFullscreen) {
                KillTimer(main_, kTimerFullscreen);
                CheckFullscreen();
            } else if (wp == kTimerCloseAll) PostCloses();
            else if (wp == kTimerCloseCheck) CheckClosed();
            else if (wp == kTimerBrowserTab) {
                KillTimer(main_, kTimerBrowserTab);
                std::vector<PendingTab> tabs;
                tabs.swap(pendingTabs_);
                for (const PendingTab& t : tabs)
                    if (auto it = links_.find(t.host); it != links_.end()) OnBrowserTab(t.host, it->second, t.win, t.tab, false);
            }
            else if (wp == kTimerAdopt) AdoptLaunched();
            else if (wp == kTimerHiddenFront) {
                KillTimer(main_, kTimerHiddenFront);
                HWND h = hiddenFront_;
                hiddenFront_ = nullptr;
                if (h) OnHiddenActivated(h);
            }
            else if (wp == kTimerRevalidate) {
                KillTimer(main_, kTimerRevalidate);
                Revalidate();
            } else if (wp == kTimerDisplaySettle) DisplaySettleTick(); else if (wp == kTimerActivity) CheckIdle();
            else if (wp == kTimerPersist) PersistNow(true);  // the disk write runs off the UI thread
            else if (wp == kTimerGoneRetry) {
                KillTimer(main_, kTimerGoneRetry);
                std::vector<HWND> pending;
                pending.swap(pendingGone_);
                for (HWND h : pending) OnMemberGone(h);  // re-queues itself if still alive
            }
            return 0;
        // Resume, unlock and a display change often arrive together: re-check once, a moment later.
        case WM_DISPLAYCHANGE:
            DisplaysChanging();
            return 0;
        case WM_SETTINGCHANGE:
            if (wp == SPI_SETWORKAREA) DisplaysChanging();  // the taskbar moved to a display that came back
            if (lp && wcscmp((const wchar_t*)lp, L"ImmersiveColorSet") == 0) OnThemeChanged();
            break;
        case WM_POWERBROADCAST:
            if (wp == PBT_APMSUSPEND) PauseActivity(L"sleep");
            if (wp == PBT_APMRESUMESUSPEND && !sessionLocked_) ResumeActivity();  // a user woke it up
            if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) DisplaysChanging();
            return TRUE;
        case WM_WTSSESSION_CHANGE:
            if (wp == WTS_SESSION_LOCK) {
                sessionLocked_ = true;
                PauseActivity(L"lock");
            } else if (wp == WTS_SESSION_UNLOCK) {
                sessionLocked_ = false;
                ResumeActivity();
            }
            if (wp == WTS_SESSION_UNLOCK || wp == WTS_REMOTE_CONNECT || wp == WTS_CONSOLE_CONNECT) DisplaysChanging();
            return 0;
        case WM_QUERYENDSESSION:
            // Logoff, shutdown, restart, or an installer/updater closing us: save the piles as they
            // are (they come back at the next start), then hand every window back (non-blocking) so
            // its "save changes?" prompt is visible.
            PauseActivity(L"exit");
            PersistNow();
            stateFrozen_ = true;
            RestoreAll();
            return TRUE;
        case WM_ENDSESSION:
            if (wp) EndSessionNow();
            else stateFrozen_ = false;  // shutdown was cancelled
            return 0;
    }
    return DefWindowProcW(main_, msg, wp, lp);
}

// ---- Work context (docs/Context_Plan_v1.md A1-A4) ----

void App::OnForeground(HWND hwnd) {
    if (hwnd) hwnd = GetAncestor(hwnd, GA_ROOT);
    if (hwnd == focusWnd_) return;
    EndFocusSpan();
    focusWnd_ = nullptr;
    focusPile_ = 0;
    focusFree_ = false;
    if (!hwnd || !IsWindowVisible(hwnd)) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId()) return;  // our cards, menus and notes are not work
    Pile* own = PileOf(hwnd);
    if (own && own->active) own->lastFocus = hwnd;
    Pile* p = own ? own : ActivePile();
    if (!p) return;  // no pile being worked on, and a window of none: nothing to file it under
    focusWnd_ = hwnd;
    focusPile_ = p->id;
    focusFree_ = own == nullptr;
    focusSince_ = NowMs();
}

void App::EndFocusSpan() {
    double now = NowMs();
    if (focusWnd_ && focusPile_ && IsWindow(focusWnd_) && context::Enabled()) {
        int sec = (int)((now - focusSince_) / 1000);
        if (sec >= 3) {  // a glance on the way to another window doesn't count
            context::Focus f;
            f.sec = sec;
            f.free = focusFree_;
            DWORD pid = 0;
            GetWindowThreadProcessId(focusWnd_, &pid);
            f.app = Lower(FileName(ProcessExePath(pid)));
            f.title = WindowTitle(focusWnd_);
            if (auto it = browserWins_.find(focusWnd_); it != browserWins_.end())
                if (auto lk = links_.find(it->second.host); lk != links_.end())
                    for (const BrowserWin& w : lk->second.windows)
                        if (w.id == it->second.win) f.url = w.url;
            context::AppendFocus(focusPile_, f);
        }
    }
    focusSince_ = now;
}

void App::Checkpoint(Pile& pile, const char* why) {
    EndFocusSpan();  // the last stretch belongs to this work; what comes after it doesn't
    if (focusPile_ == pile.id) {
        focusWnd_ = nullptr;
        focusPile_ = 0;
    }
    // The window used last: the one followed while it was open, else the front-most of its windows.
    const Member* last = pile.lastFocus ? pile.Find(pile.lastFocus) : nullptr;
    if (!last) {
        auto front = pile.FrontToBack(1);
        if (!front.empty()) last = front[0];
    }
    if (last) {
        pile.ctx.lastTitle = IsWindow(last->hwnd) ? WindowTitle(last->hwnd) : last->title;
        pile.ctx.lastApp = FriendlyAppName(FileName(last->exePath));
    }
    pile.ctx.at = NowFileTime();
    pile.lastFocus = nullptr;
    context::AppendEvent(pile.id, why, pile.ctx.lastTitle);
    PersistSoon();
}

void App::AskNext(int pileId) {
    Pile* p = FindPile(pileId);
    if (!p || !p->folded || p->active || quitting_) return;
    OnPileNextClick(*p);
}

void App::EditNext(Pile& pile, const RECT& at) {
    int id = pile.id;
    InlineEditOptions o;
    o.maxLength = 120;
    o.label = L"'" + pile.name + L"'에 돌아오면 이어서 할 일";
    o.hint = pile.ctx.next.empty() ? L"예) 3장 표 정리부터, 김 과장 회신 확인 · Enter 저장 · Esc 건너뛰기"
                                   : L"Enter 저장 · Esc 그대로 두기 · 다 지우고 Enter면 비워요";
    o.dot = true;
    o.dotColor = pile.color;
    o.bold = false;
    std::wstring out;
    bool saved = InlineEdit(at, pile.ctx.next, DpiForPoint({at.left, at.top}), nullptr, out, o);
    Pile* p = FindPile(id);
    if (!p || !saved || out == p->ctx.next) return;
    // What was next is now what was done last (the note before this one), unless it was only cleared.
    PileContext before = p->ctx;
    if (!p->ctx.next.empty() && !out.empty()) p->ctx.done = p->ctx.next;
    p->ctx.next = out;
    context::AppendEvent(id, "note", out);
    Refresh(*p);
    if (organizer_) organizer_->Refresh();
    PersistSoon();
    // Say it was kept: the card may be out of sight (in the edge panel, put away).
    std::wstring text = out.empty() ? L"'" + p->name + L"'의 이어서 할 일을 지웠어요"
                                    : L"'" + p->name + L"' 이어서 할 일: " + out;
    ShowUndoToast(text, {at.left, at.top}, [this, id, before] {
        Pile* q = FindPile(id);
        if (!q) return;
        q->ctx = before;
        Refresh(*q);
        if (organizer_) organizer_->Refresh();
        PersistSoon();
    });
}

void App::OnPileNextClick(Pile& pile) {
    UINT dpi = DpiForPoint(pile.pos);
    if (!pile.docked && pile.view->visible()) {
        EditNext(pile, pile.view->NextEditRect(dpi));
        return;
    }
    // No card on the desktop (kept in the edge panel, or open): at the top of the display under the pointer.
    POINT pt;
    GetCursorPos(&pt);
    RECT work = WorkAreaForPoint(pt);
    dpi = DpiForPoint(pt);
    int w = Scale(380, dpi), x = (work.left + work.right - w) / 2, y = work.top + Scale(64, dpi);
    EditNext(pile, {x, y, x + w, y + Scale(52, dpi)});
}

void App::OnPileStatusClick(Pile& pile, POINT pt) {
    PileStatus now = pile.ctx.status;
    std::vector<MenuItem> items;
    items.push_back({kMenuStatusAuto, L"자동", now == PileStatus::None ? L"✓" : L"펼치면 진행 중"});
    for (PileStatus s : {PileStatus::Working, PileStatus::Waiting, PileStatus::Paused, PileStatus::Done})
        items.push_back({kMenuStatusAuto + (UINT)s, StatusLabel(s), now == s ? L"✓" : L""});
    int id = pile.id;
    UINT chosen = ShowMenu(items, pt);
    Pile* p = FindPile(id);
    if (!p || chosen < kMenuStatusAuto || chosen > kMenuStatusAuto + (UINT)PileStatus::Done) return;
    PileStatus s = (PileStatus)(chosen - kMenuStatusAuto);
    if (s == p->ctx.status) return;
    p->ctx.status = s;
    context::AppendEvent(id, "status", *StatusLabel(s) ? StatusLabel(s) : L"자동");
    Refresh(*p);
    if (organizer_) organizer_->Refresh();
    PersistSoon();
}

void App::ShowResume(Pile& pile) {
    // Only after a real break (30 minutes or more), and only with something to say.
    const PileContext& c = pile.ctx;
    if (!context::Enabled() || !c.at || HoursSince(c.at) < 0.5) return;
    if (c.done.empty() && c.next.empty() && c.lastTitle.empty()) return;
    ResumeSpec s;
    s.pileName = pile.name;
    s.color = pile.color;
    s.when = WhenText(c.at);
    s.done = c.done;
    s.next = c.next;
    s.lastApp = c.lastApp;
    s.lastTitle = c.lastTitle;
    // On the display of its front window (where the work comes back).
    POINT at = pile.pos;
    auto front = pile.FrontToBack(1);
    if (!front.empty()) {
        const RECT& r = front[0]->placement.rcNormalPosition;
        if (r.right > r.left) at = {(r.left + r.right) / 2, (r.top + r.bottom) / 2};
    }
    int id = pile.id;
    ShowResumeCard(
        s, at,
        [this, id](const RECT& r) {
            if (Pile* p = FindPile(id)) EditNext(*p, r);
        },
        [this, id] {
            // The window used last, by its title then (else the first of the same app), to the front.
            Pile* p = FindPile(id);
            if (!p) return;
            Member* hit = nullptr;
            for (auto& m : p->members)
                if (IsWindow(m.hwnd) && WindowTitle(m.hwnd) == p->ctx.lastTitle) hit = &m;
            if (!hit)
                for (auto& m : p->members)
                    if (!hit && IsWindow(m.hwnd) && FriendlyAppName(FileName(m.exePath)) == p->ctx.lastApp) hit = &m;
            if (!hit) return;
            if (IsIconic(hit->hwnd)) ShowWindow(hit->hwnd, SW_RESTORE);
            SetForegroundWindow(hit->hwnd);
        });
}

// ---- Browser link (app/browser_protocol.h, extension/) ----

void App::RegisterBrowserHost() {
    // A Chromium browser finds a native messaging host through a registry key that names the host's manifest.
    // Written at every start (the app may have moved with an update), for the browsers this user has.
    if (UsingTestDataDir()) return;
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring host = self;
    host = host.substr(0, host.find_last_of(L'\\') + 1) + browser::kHostExe;
    if (GetFileAttributesW(host.c_str()) == INVALID_FILE_ATTRIBUTES) {
        Log("browser: no host next to the app; the browser extension can't link");
        return;
    }
    std::wstring manifest = AppDataDir() + L"\\browser-host.json";
    std::string text = "{\"name\":" + json::Quote(browser::kHostName) +
                       ",\"description\":\"Sideck\",\"path\":" + json::Quote(host) +
                       ",\"type\":\"stdio\",\"allowed_origins\":[" +
                       json::Quote(L"chrome-extension://" + std::wstring(browser::kExtensionId) + L"/") + "]}";
    if (!WriteFileReplacing(manifest, text, false)) return;
    static const wchar_t* const kBrowsers[] = {
        L"Software\\Google\\Chrome", L"Software\\Microsoft\\Edge", L"Software\\BraveSoftware\\Brave-Browser",
        L"Software\\Naver\\Naver Whale", L"Software\\Chromium"};
    for (const wchar_t* root : kBrowsers) {
        HKEY k = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, root, 0, KEY_READ, &k) != ERROR_SUCCESS) continue;  // not installed
        RegCloseKey(k);
        std::wstring key = std::wstring(root) + L"\\NativeMessagingHosts\\" + browser::kHostName;
        wchar_t now[1024] = {};
        DWORD size = sizeof(now);
        if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, now, &size) == ERROR_SUCCESS &&
            manifest == now)
            continue;
        RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), nullptr, REG_SZ, manifest.c_str(),
                        (DWORD)((manifest.size() + 1) * sizeof(wchar_t)));
    }
}

void App::OnBrowserData(HWND host, ULONG_PTR kind, const std::string& data) {
    if (kind == browser::kHello) {
        BrowserLink& link = links_[host];
        link.exe = Lower(Widen(data));
        Log("browser: linked (%s, %zu profiles)", Utf8(FileName(link.exe)).c_str(), links_.size());
        return;
    }
    if (kind == browser::kBye) {
        DropBrowserLink(host);
        return;
    }
    auto it = links_.find(host);
    if (kind != browser::kMessage || it == links_.end()) return;  // no hello yet: the host says it again shortly
    json::Value v;
    if (!json::Parse(data, v) || v.type != json::Value::Type::Object) return;
    OnBrowserMessage(host, it->second, v);
}

void App::OnBrowserMessage(HWND host, BrowserLink& link, const json::Value& msg) {
    const json::Value* t = msg.Get("t");
    std::string type = t ? t->str : std::string();
    auto num = [&](const char* key) {
        const json::Value* x = msg.Get(key);
        return x && x->type == json::Value::Type::Number ? (int)x->Int(-1) : -1;
    };
    if (type == "windows") {
        link.windows.clear();
        if (const json::Value* list = msg.Get("list"))
            for (const json::Value& w : list->arr) {
                BrowserWin bw;
                if (auto* x = w.Get("id")) bw.id = (int)x->Int();
                if (auto* x = w.Get("title")) bw.title = x->WStr();
                if (auto* x = w.Get("url")) bw.url = x->WStr();
                if (auto* x = w.Get("tabs"))
                    for (const json::Value& u : x->arr) bw.tabs.push_back(u.WStr());
                link.windows.push_back(std::move(bw));
            }
        for (auto it = browserWins_.begin(); it != browserWins_.end();) {  // closed meanwhile
            bool gone = it->second.host == host &&
                        std::none_of(link.windows.begin(), link.windows.end(),
                                     [&](const BrowserWin& w) { return w.id == it->second.win; });
            it = gone || !IsWindow(it->first) ? browserWins_.erase(it) : std::next(it);
        }
        PairByTitle(host, link);
        TakeBrowserTabs(host, link);
    } else if (type == "focus") {
        // The extension's window in front is the browser window Windows has in front.
        HWND fg = GetForegroundWindow();
        if (fg) fg = GetAncestor(fg, GA_ROOT);
        if (fg && IsWindowOfBrowser(fg, link.exe)) {
            PairBrowserWindow(fg, host, num("win"));
            TakeBrowserTabs(host, link);
        }
    } else if (type == "tab") {
        OnBrowserTab(host, link, num("win"), num("tab"));
    } else if (type == "detached") {
        OnBrowserDetached(host, num("from"), num("win") >= 0);
    } else if (type == "hello") {
        const json::Value* v = msg.Get("v");
        Log("browser: extension %s", v ? v->str.c_str() : "?");
    }
}

void App::SendToBrowser(HWND host, const std::string& msg) {
    if (!IsWindow(host)) {
        DropBrowserLink(host);
        return;
    }
    COPYDATASTRUCT cds{browser::kMessage, (DWORD)msg.size(), (void*)msg.data()};
    DWORD_PTR result = 0;
    if (!SendMessageTimeoutW(host, WM_COPYDATA, (WPARAM)main_, (LPARAM)&cds, SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 1000,
                             &result))
        Log("browser: the host didn't take a message (%lu)", GetLastError());
}

void App::DropBrowserLink(HWND host) {
    links_.erase(host);
    for (auto it = browserWins_.begin(); it != browserWins_.end();)
        it = it->second.host == host ? browserWins_.erase(it) : std::next(it);
    pendingTabs_.erase(std::remove_if(pendingTabs_.begin(), pendingTabs_.end(),
                                      [&](const PendingTab& t) { return t.host == host; }),
                       pendingTabs_.end());
}

bool App::IsWindowOfBrowser(HWND hwnd, const std::wstring& exe) {
    if (WindowClass(hwnd).rfind(L"Chrome_WidgetWin_", 0) != 0) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    std::wstring path = Lower(ProcessExePath(pid));
    return exe.empty() ? IsChromiumBrowser(path) : path == exe;
}

void App::PairBrowserWindow(HWND hwnd, HWND host, int win) {
    if (!hwnd || win < 0) return;
    auto cur = browserWins_.find(hwnd);
    if (cur != browserWins_.end() && cur->second.host == host && cur->second.win == win) return;
    for (auto it = browserWins_.begin(); it != browserWins_.end();)
        it = it->second.host == host && it->second.win == win ? browserWins_.erase(it) : std::next(it);
    browserWins_[hwnd] = {host, win};
    // Already folded (Sideck just started, or the browser linked later): its tabs can sleep now.
    if (Pile* p = PileOf(hwnd))
        if (Member* m = p->Find(hwnd); m && m->hidden && !pendingHide_.count(hwnd)) SleepBrowserTabs({hwnd});
}

void App::PairByTitle(HWND host, BrowserLink& link) {
    // Only a pile's windows matter, and only a title that one window of the browser has (two "새 탭": neither).
    for (const BrowserWin& w : link.windows) {
        if (w.title.empty() || std::any_of(browserWins_.begin(), browserWins_.end(), [&](const auto& e) {
                return e.second.host == host && e.second.win == w.id;
            }))
            continue;
        int same = 0;
        for (const auto& [h, other] : links_)
            if (other.exe == link.exe)
                for (const BrowserWin& o : other.windows) same += o.title == w.title;
        if (same != 1) continue;
        HWND found = nullptr;
        int n = 0;
        for (auto& p : piles_)
            for (Member& m : p->members) {
                if (browserWins_.count(m.hwnd)) continue;
                std::wstring exe = Lower(m.exePath);
                if (link.exe.empty() ? !IsChromiumBrowser(exe) : exe != link.exe) continue;
                std::wstring title = WindowTitle(m.hwnd);  // "<tab> - Google Chrome", also while put away
                if (title.compare(0, w.title.size(), w.title) == 0 &&
                    (title.size() == w.title.size() || title[w.title.size()] == L' ')) {
                    found = m.hwnd;
                    ++n;
                }
            }
        if (n == 1) PairBrowserWindow(found, host, w.id);
    }
}

void App::TakeBrowserTabs(HWND host, const BrowserLink& link) {
    bool changed = false;
    for (const auto& [hwnd, ref] : browserWins_) {
        if (ref.host != host) continue;
        auto w = std::find_if(link.windows.begin(), link.windows.end(), [&](const BrowserWin& b) { return b.id == ref.win; });
        Pile* p = w == link.windows.end() ? nullptr : PileOf(hwnd);
        Member* m = p ? p->Find(hwnd) : nullptr;
        if (m && m->tabs != w->tabs) {
            m->tabs = w->tabs;
            changed = true;
        }
    }
    if (changed) PersistSoon();
}

void App::OnBrowserTab(HWND host, BrowserLink& link, int win, int tab, bool retry) {
    if (win < 0 || tab < 0) return;
    double now = NowMs();
    for (auto it = rehide_.begin(); it != rehide_.end();)  // answers that never came
        it = now - it->second.at > 10000 ? rehide_.erase(it) : std::next(it);
    // Folded: put away, or put on screen by the browser itself a moment ago (for this very tab, it seems).
    auto folded = [&](HWND h) {
        Pile* p = PileOf(h);
        Member* m = p && p->folded && !p->active && IsWindow(h) ? p->Find(h) : nullptr;
        if (!m) return false;
        auto shown = shownByApp_.find(h);
        return m->hidden || (shown != shownByApp_.end() && now - shown->second < 2000);
    };
    HWND hwnd = nullptr;
    for (const auto& [h, ref] : browserWins_)
        if (ref.host == host && ref.win == win) hwnd = h;
    if (!hwnd) {
        // Not paired yet: the one folded window of this browser that it has just put on screen.
        HWND only = nullptr;
        int n = 0;
        for (const auto& [h, at] : shownByApp_)
            if (now - at < 2000 && IsWindowOfBrowser(h, link.exe) && folded(h)) only = h, ++n;
        if (n != 1) {
            if (retry && !n) {
                pendingTabs_.push_back({host, win, tab});
                SetTimer(main_, kTimerBrowserTab, 400, nullptr);
            }
            return;
        }
        hwnd = only;
        PairBrowserWindow(hwnd, host, win);
    }
    if (!folded(hwnd)) return;
    Log("browser: a link landed in a folded window of pile %d; it goes to a new window", PileOf(hwnd)->id);
    rehide_[hwnd] = {now, false};
    SendToBrowser(host, "{\"t\":\"detach\",\"tab\":" + std::to_string(tab) + ",\"from\":" + std::to_string(win) + "}");
}

void App::OnBrowserDetached(HWND host, int from, bool ok) {
    HWND hwnd = nullptr;
    for (const auto& [h, ref] : browserWins_)
        if (ref.host == host && ref.win == from) hwnd = h;
    auto r = hwnd ? rehide_.find(hwnd) : rehide_.end();
    if (r == rehide_.end()) return;
    Pile* p = PileOf(hwnd);
    Member* m = p && p->folded && !p->active ? p->Find(hwnd) : nullptr;
    if (!ok || !m) {  // it stays out, as without the extension
        rehide_.erase(r);
        return;
    }
    r->second.detached = true;
    if (!m->hidden && IsWindowVisible(hwnd)) {
        rehide_.erase(r);
        HideMembers(*p, {hwnd}, false, false);
    }
    // Still put away: Windows hasn't shown it yet; if it does, OnMemberShown puts it back.
}

void App::SleepBrowserTabs(const std::vector<HWND>& windows) {
    if (!browserSleep_) return;
    for (HWND h : windows) {
        auto it = browserWins_.find(h);
        if (it == browserWins_.end()) continue;
        BrowserRef ref = it->second;
        SendToBrowser(ref.host, "{\"t\":\"discard\",\"win\":" + std::to_string(ref.win) + "}");
    }
}

}  // namespace wp
