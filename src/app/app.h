// Application core: owns the piles, reacts to drags/clicks, hides and restores real windows,
// keeps the recovery journal current and runs the tray icon.
#pragma once

#include <windows.h>
#include <shellapi.h>

#include <functional>
#include <map>
#include <set>
#include <memory>
#include <string>
#include <vector>

#include "app/background.h"
#include "groups/pile.h"
#include "interaction/drag_watcher.h"
#include "preview/snapshot.h"
#include "surface/organizer.h"
#include "surface/pile_window.h"
#include "surface/window_marks.h"
#include "ui/guide_window.h"
#include "ui/stats_window.h"
#include "ui/work_frame.h"

namespace wp {

namespace json {
struct Value;
}

// Posted to the running instance's main window by a second launch: show the guide.
constexpr UINT WM_APP_SHOW_GUIDE = WM_APP + 10;
// `WindowPiles.exe --stats`: the running instance opens "작업 기록".
constexpr UINT WM_APP_SHOW_STATS = WM_APP + 11;
constexpr wchar_t kMainWindowClass[] = L"WindowPilesMain";

// The theme the user picked in 설정 (theme.light / theme.dark in the data folder), else Windows' app mode.
bool PrefersDark();

class App : public PileHost, public DragHost, public OrganizerHost {
public:
    App();
    ~App() override;
    int Run();

    // PileHost (cards and the top tab)
    void OnPileClick(Pile& pile) override;
    void OnPileMoved(Pile& pile) override;
    void OnPileMenu(Pile& pile, POINT pt) override;
    void OnMissingClick(Pile& pile, int index) override;
    void OnPileDragging(Pile& pile) override;
    // OrganizerHost
    std::vector<Pile*> OrganizerPiles() override;
    void OnOrganizerOpen(Pile& pile) override;
    void OnOrganizerCarryOut(Pile& pile, double fx, double fy) override;
    void OnOrganizerMenu(Pile* pile, POINT screenPt) override;
    void OnOrganizerMoved() override;
    void OnOrganizerReorder(const std::vector<int>& pileIds) override;
    void OnOrganizerFilesDropped(Pile& pile, const std::vector<std::wstring>& paths) override;
    void OnFilesDropped(Pile& pile, const std::vector<std::wstring>& paths) override;
    void OnFileClick(Pile& pile, int index) override;
    void OnFileRemove(Pile& pile, int index) override;
    void OnPileRename(Pile& pile) override;
    void OnInterruptClick() override { Interrupt(); }
    void OnPileStatusClick(Pile& pile, POINT pt) override;
    void OnPileNextClick(Pile& pile) override;

    // DragHost
    bool CanPile(HWND hwnd) override;
    std::wstring PileNameOf(HWND hwnd) override;
    void OnDragTargetsShown(HWND dragged) override;
    void OnDragHover(HWND dragged, POINT cursor) override;
    void OnDragDrop(HWND dragged, const WINDOWPLACEMENT& before, POINT cursor, DropZone zone) override;
    void OnDragEnd() override;
    bool HasOpenPile() override { return frame_ != nullptr; }

private:
    static LRESULT CALLBACK MainProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT HandleMain(UINT msg, WPARAM wp, LPARAM lp);
    static void CALLBACK OnObjectEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD,
                                       DWORD);

    // pile operations
    Pile* PileAt(POINT pt);
    Pile* PileOf(HWND hwnd);
    Pile* FindPile(int id);
    Pile* ActivePile();
    Pile& CreatePile(POINT nearPt);
    void AddMember(Pile& pile, HWND hwnd, const WINDOWPLACEMENT& placement);  // as it is now; not hidden yet
    void RemovePile(Pile& pile);
    void HideMembers(Pile& pile, const std::vector<HWND>& hwnds, bool readPlacement, bool animate = true);
    // `ask`: the user folded it (not a switch or a restart): after real work on it, ask for the next step.
    // `why`: the journal's word for it ("fold", "interrupt").
    void Fold(Pile& pile, bool ask = false, const char* why = "fold");
    // A fold's previews are in (taken off the UI thread): its windows that are still put away go now.
    void FinishHide(SnapshotEngine::Done* result);
    struct PendingFold {
        uint64_t token = 0;
        int pileId = 0;
        std::vector<HWND> windows;
        std::vector<RECT> from;  // where they were, for the gather animation
        bool readPlacement = true, animate = true;
    };
    std::vector<PendingFold> pendingFolds_;
    std::map<HWND, uint64_t> pendingHide_;  // put away, still on screen until its fold's previews are in
    uint64_t foldSeq_ = 0;
    void Activate(Pile& pile);                 // open and mark as "being worked on"
    void Expand(Pile& pile, bool makeActive);  // bring hidden windows back
    void Dissolve(Pile& pile);
    // 다 끝났어요, 창 모두 닫기: asked first (ui/close_confirm.h). The windows come out of the pile, which is gone,
    // and once they are on screen each is asked to close (WM_CLOSE, never killed), so a "save changes?" prompt
    // is seen. A moment later, windows still open (waiting on such a prompt) are mentioned.
    void CloseAllWindows(Pile& pile, POINT anchor);
    void PostCloses();
    void CheckClosed();
    // 되돌리기 (ui/undo_toast.h): putting a window in, taking one out and undoing a pile can be taken back for a
    // few seconds. A pile that is gone meanwhile comes back as it was (name, color, place, reopen list, files).
    struct PileShape {
        int id = 0;
        std::wstring name;
        bool customName = false;
        COLORREF color = 0;
        bool docked = false;
        int dockOrder = 0;
        bool folded = true;
        POINT pos{};
        std::vector<MissingWindow> missing;
        std::vector<std::wstring> files;
        PileContext ctx;
    };
    PileShape ShapeOf(const Pile& pile) const;
    Pile& Recreate(const PileShape& shape);  // with no windows yet
    void UndoDrop(HWND hwnd, const WINDOWPLACEMENT& before, int targetId, const PileShape* owner);
    void UndoTakeOut(HWND hwnd, const PileShape& shape);
    void UndoDissolve(const PileShape& shape, const std::vector<HWND>& windows);
    void TakeOut(HWND hwnd, const WINDOWPLACEMENT& before);  // remove one window from its pile
    void RestoreAll();
    void EditStyle(Pile& pile, POINT anchor);
    void ShowCard(Pile& pile);     // show its card again in its place in the stacking order
    void Refresh(Pile& pile);      // rename + redraw card / frame
    void RefreshSoon(Pile& pile);  // same, once per burst of changes
    void UpdatePreviews(Pile& pile);  // images only for the cards in front
    void VerifyHidden();
    // Recovery journal (hidden windows) + schedules a pile-state save. SaveJournal coalesces a burst
    // of changes into one write; SaveJournalNow writes at once (always before hiding windows).
    void SaveJournal();
    void SaveJournalNow();
    void PostFlush();
    void Flush();

    // persistence across restarts, updates and reboots
    int RestoreSavedPiles();  // returns how many leftover hidden windows were recovered
    void PersistSoon();
    void PersistNow(bool background = false);
    void AddMissing(Pile& pile, const Member& m);
    void ClaimMissing(Pile& pile, const Member& m);
    static bool AutostartEnabled();
    static void SetAutostart(bool on);

    void OnMemberGone(HWND hwnd);
    void OnMemberShown(HWND hwnd);
    void OnHiddenActivated(HWND hwnd);  // a browser brought a folded window forward: a new window instead
    void Revalidate();                 // after resume/unlock/display change: drop dead members, redraw
    // Displays are changing (plugged in one by one after sleep, unplugged, rearranged): re-check once they
    // pause, then once a second for a few seconds while they settle.
    void DisplaysChanging();
    void OnThemeChanged();             // Windows switched between light and dark app mode
    void DisplaySettleTick();
    // A full-screen app (a video, a game, a presentation) on a display: the cards, the edge panel, the open
    // pile's frame and the window marks there step aside until it leaves. Looked at when the foreground window
    // changes and when Explorer says a full-screen app opened or closed (an app bar's ABN_FULLSCREENAPP);
    // nothing is polled.
    void CheckFullscreen();
    bool OnFullscreen(const RECT& r) const;
    bool OrganizerOnFullscreen() const;
    bool FrameOnFullscreen(const WorkFrame* frame) const;
    std::vector<HMONITOR> fullscreen_;  // displays with a full-screen app in front, sorted
    bool appBar_ = false;               // main_ is registered as an app bar (for ABN_FULLSCREENAPP)
    void EndSessionNow();              // logoff/shutdown/update: state already saved; exit without blocking
    void ShowStillHidden();            // fallback when a restore is stuck on a frozen app
    // After a restart, windows that apps reopen with the same app + title go back into their pile.
    void UpdateReclaim();
    void TryReclaim(HWND hwnd, bool justShown);
    // Opening a pile reopens its closed apps (once per app); their next window joins the pile.
    void RelaunchMissing(Pile& pile);
    void LaunchIntoPile(Pile& pile, const MissingWindow& w);
    // A Chromium browser window to bring back: true when it was handled as the browser's last session (the
    // browser started with it restored, or a hint to restore it in the running browser) instead of a new window.
    bool RestoreBrowserWindows(const MissingWindow& w);
    // Folding a pile with browser windows: once per profile and run, a note if that browser won't bring its
    // windows back after a restart (its "On startup" setting).
    void CheckBrowserStartup(const Pile& pile);
    void RememberLaunch(Member& m);  // how to bring its window back later (app/relaunch.h)

    // Work context (docs/Context_Plan_v1.md A1-A4): where the work in each pile stands.
    //  - The window in front is followed (the foreground hook, nothing polled): each stretch on one window goes
    //    into the journal of its pile, or of the pile being worked on (activity/context_journal.h).
    //  - Folding a pile that was worked on makes a checkpoint: when, and the window used last (PileContext).
    //    After 10 minutes or more of work, folding it by hand asks for the next step (설정 to turn off).
    //  - Opening a pile put away 30 minutes or more ago shows where it stopped (ui/resume_card.h).
    void OnForeground(HWND hwnd);
    void EndFocusSpan();  // the stretch on the window in front so far, into the journal
    HWND focusWnd_ = nullptr;
    int focusPile_ = 0;
    bool focusFree_ = false;  // in no pile: used while focusPile_ was being worked on
    double focusSince_ = 0;
    void Checkpoint(Pile& pile, const char* why);
    void AskNext(int pileId);  // after a fold: "이어서 할 일" on its card
    void EditNext(Pile& pile, const RECT& at);
    void ShowResume(Pile& pile);
    bool askNext_ = true;  // 설정: 접을 때 이어서 할 일 묻기

    // Browser link (app/browser_protocol.h, extension/): the "Sideck for Chrome" extension, one connection per
    // browser profile, each relayed by a WindowPilesHost.exe. With it, Sideck knows which browser window is which
    // window of the extension, and:
    //   1. a link from another app that lands in a folded window moves to a window of its own (the extension
    //      detaches the tab) and the folded window goes back into its pile;
    //   2. folding a browser window discards its other tabs (설정: 접은 크롬 창 탭 잠재우기);
    //   3. each browser window's tab addresses are kept with its pile (Member::tabs), to reopen it after a reboot.
    // Windows are paired when the extension says which of its windows has the focus (the foreground window is
    // that one), or by the title of the active tab when only one window of the piles has it.
    struct BrowserWin {
        int id = 0;
        std::wstring title;  // its active tab's
        std::wstring url;    // ... and its address
        std::vector<std::wstring> tabs;
    };
    struct BrowserLink {
        std::wstring exe;  // the browser (lower case); empty if the host couldn't tell
        std::vector<BrowserWin> windows;
    };
    struct BrowserRef {
        HWND host = nullptr;
        int win = 0;
    };
    std::map<HWND, BrowserLink> links_;       // host's relay window → its profile
    std::map<HWND, BrowserRef> browserWins_;  // a pile's browser window → its window in the extension
    std::map<HWND, double> shownByApp_;       // folded windows their app put on screen itself (OnMemberShown), when
    struct Rehide {
        double at = 0;
        bool detached = false;  // the link's tab is out of it
    };
    std::map<HWND, Rehide> rehide_;  // a link's tab moved out of it: back into its pile once it is out
    bool browserSleep_ = true;       // 설정: 접은 크롬 창 탭 잠재우기
    void RegisterBrowserHost();      // the host's manifest and registry entries (Chrome, Edge, Brave, Whale)
    void OnBrowserData(HWND host, ULONG_PTR kind, const std::string& data);
    void OnBrowserMessage(HWND host, BrowserLink& link, const json::Value& msg);
    void SendToBrowser(HWND host, const std::string& msg);
    bool IsWindowOfBrowser(HWND hwnd, const std::wstring& exe);
    void PairBrowserWindow(HWND hwnd, HWND host, int win);
    void PairByTitle(HWND host, BrowserLink& link);
    void TakeBrowserTabs(HWND host, const BrowserLink& link);  // the paired windows' tabs into their members
    // 1: a tab no other tab opened. `retry`: once more a moment later if the window isn't known yet (the
    // browser may put the folded window on screen just after it says so).
    void OnBrowserTab(HWND host, BrowserLink& link, int win, int tab, bool retry = true);
    struct PendingTab {
        HWND host = nullptr;
        int win = 0, tab = 0;
    };
    std::vector<PendingTab> pendingTabs_;
    void OnBrowserDetached(HWND host, int from, bool ok);
    void SleepBrowserTabs(const std::vector<HWND>& windows);  // 2: just folded
    void DropBrowserLink(HWND host);
    void AdoptLaunched();             // started from a card, no new window: take its running one
    // The next window of `exePath` (within a minute) joins the pile: it was opened from the pile.
    void JoinNextWindow(Pile& pile, const std::wstring& exePath);
    // Files kept with the pile: open those not already open in it; open one with the app it belongs to.
    void OpenPileFiles(Pile& pile);
    void OpenPileFile(Pile& pile, const std::wstring& path);
    void FoldReclaimed();  // windows matched in the last moment, put away together
    // Activity log ("작업 기록"): which pile is open, minus lock/sleep/idle/exit time.
    void TrackActivity();
    void PauseActivity(const wchar_t* reason);
    void ResumeActivity();
    void CheckIdle();  // runs once a minute, only while a pile is being worked on
    void SetActivityEnabled(bool on);
    void ShowStats();
    // Notification badges for hidden windows (their taskbar buttons are gone).
    void UpdateTitleHooks();          // watch title changes only in processes that own hidden windows
    void OnTitleChanged(HWND hwnd);   // unread count in the title
    void OnAttention(HWND hwnd);      // the app flashed its (hidden) taskbar button
    static void CALLBACK OnTitleEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD,
                                      DWORD);

    // shell
    void AddTrayIcon();
    void ShowTrayMenu();
    void ShowGuide();     // 설정 · 사용법, on 사용법
    void ShowSettings();  // ... on 설정
    // `onClick`: what clicking the note does (nothing when empty; replaced by the next note).
    void Notify(const std::wstring& title, const std::wstring& text, std::function<void()> onClick = {});
    POINT NextSlot(POINT nearPt);
    std::wstring AutoName(const Pile& pile) const;
    void Quit();

    HWND main_ = nullptr;
    HICON icon_ = nullptr;      // color mark (balloons)
    HICON trayIcon_ = nullptr;  // the color mark at the notification area's size
    NOTIFYICONDATAW nid_{};
    UINT taskbarCreatedMsg_ = 0;
    HWINEVENTHOOK objectHook_ = nullptr;
    HWINEVENTHOOK foregroundHook_ = nullptr;
    HWND hiddenFront_ = nullptr;   // folded window that just became the foreground one
    HWND newWindowFor_ = nullptr;  // ... the last one a new window was opened for, and when
    double newWindowAt_ = 0;

    std::vector<std::unique_ptr<Pile>> piles_;
    std::unique_ptr<WorkFrame> frame_;  // for the active pile
    std::unique_ptr<Organizer> organizer_;  // the edge organizer, when turned on
    void SetOrganizer(bool on);
    // "항상 위로" (default) / "숨기기" from the tray icon: hide every card, the organizer and the open pile's
    // frame while focusing; the windows themselves stay as they are. Not remembered across starts.
    bool uiHidden_ = false;
    void SetUiHidden(bool hide);
    void UpdateFrame();  // frame_->Update(), then the organizer back above it
    // A tab in its pile's color on each window of a pile that is out on the screen (설정: 창에 더미 색 표시).
    std::unique_ptr<WindowMarks> marks_;
    void SetMarks(bool on);
    void UpdateMarks();
    // Keep a pile in the organizer (its card leaves the desktop; in the empty slot under `at` if there is one)
    // or take it out, its card landing at `at` (screen px) or next to the bookmark.
    void Dock(Pile& pile, bool on, const POINT* at = nullptr);
    std::unique_ptr<GuideWindow> guide_;
    int nextId_ = 1;
    uint64_t nextStamp_ = 1;  // for Member::stamp (stacking order when put away)
    int colorIndex_ = 0;
    SnapshotEngine snapshots_;
    std::unique_ptr<DragWatcher> drag_;
    bool quitting_ = false;
    bool stateFrozen_ = false;  // shutting down: keep the saved piles as they were
    std::vector<HWND> pendingGone_;  // destroy events seen before the window was fully gone
    std::vector<HWND> toFront_;      // windows to raise once their async restore has landed, back-most first
    int toFrontWaits_ = 0;
    double startedMs_ = 0;
    bool afterBoot_ = false;  // started soon after Windows did: windows reopened with their old title come back
    bool reclaimActive_ = false;
    HWINEVENTHOOK nameHook_ = nullptr;  // only while reclaiming (title changes are frequent)
    int reclaimed_ = 0;
    std::map<DWORD, std::wstring> reclaimExe_;  // pid → exe path, while reclaiming
    std::vector<HWND> reclaimPending_;          // matched, waiting to be folded together
    std::multimap<std::wstring, int> launchJoin_;  // lower-case exe → pile id, one per start: apps reopened from a card
    std::vector<std::pair<int, std::wstring>> adoptPending_;  // pile id, app key: started, waiting for a window
    std::wstring displaysKey_;  // the displays as last seen: the organizer is laid out again when they change
    int settleTicks_ = 0;       // display re-checks still to come (DisplaySettleTick)
    double launchJoinUntil_ = 0;                // their windows join until then
    // A browser's last session is being restored: until then, windows with the title of a window a pile is
    // missing go back into it (as right after a reboot).
    double restoreUntil_ = 0;
    std::map<std::wstring, double> browserRestored_;  // browser profile key → when its session was restored / hinted
    std::set<std::wstring> startupChecked_;           // browser profiles whose startup setting was looked at
    std::function<void()> noteClick_;                 // what clicking the last note does
    std::vector<HWND> untitledShown_;           // appeared without a title yet: their first title still counts as new
    UINT shellHookMsg_ = 0;                        // HSHELL_* notifications from Explorer
    std::map<DWORD, HWINEVENTHOOK> titleHooks_;    // pid → title-change hook scoped to that process
    BackgroundApps background_;  // apps whose every window is put away step back (memory priority, EcoQoS)
    bool restApps_ = true;  // 설정: 더미 속 앱 쉬게 하기
    void UpdateBackground();
    // 끼어들기 키 (Win+Alt+Space, 설정 to turn off): what is on the desk is put away, nothing asked. In a
    // pile, it folds together with the other windows out on the screen: the desk is clear for what came
    // up. With no pile open, the windows out become a new pile and the pile that was interrupted opens.
    void Interrupt();
    std::vector<HWND> DeskWindows();  // out on the screen (any display, this desktop), in no pile
    void UpdateAway();  // the "돌아가기" tab, while away from the interrupted pile
    std::unique_ptr<WorkFrame> away_;
    void SetInterruptKey(bool on);
    bool interruptKey_ = false;  // registered
    int interruptedPile_ = 0;    // the pile to go back to when the interruption is put away (0: none)
    bool interruptTold_ = false; // the "press again to go back" hint shown this run
    bool journalDirty_ = false;
    bool flushPosted_ = false;
    std::vector<int> refreshIds_;  // piles to redraw at the next flush

    std::vector<HWND> closing_;  // asked to close (창 모두 닫기): once they are out, then checked
    int closeWaits_ = 0;
    std::unique_ptr<StatsWindow> stats_;
    int trackedPile_ = 0;          // pile last written as open in the activity log (0: none)
    bool activityPaused_ = false;  // lock / sleep / exit
    bool idlePaused_ = false;      // no input for a while
    bool sessionLocked_ = false;

    static App* instance_;
};

}  // namespace wp
