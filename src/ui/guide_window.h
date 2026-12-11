// "설정 · 사용법": one card in the middle of the screen with two tabs. 설정 holds everything that can be
// set (start with Windows, show or hide the app's surfaces, the edge panel: on/off, display, side, slide;
// the memo folder); 사용법 is the how-to (first run, menus, second launch).
#pragma once

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

#include "common/displays.h"

namespace wp {

struct AppSettings {
    bool autostart = false;
    bool shown = true;       // cards, organizer and frame on screen ("항상 위로"), or put away ("숨기기")
    bool marks = true;       // a tab in the pile's color on each window of an open pile
    bool rest = true;        // apps whose every window is in a pile step back (app/background.h)
    bool interrupt = true;   // the 끼어들기 key (Win+Alt+Space) puts what is on the desk away
    bool browserSleep = true;  // folded browser windows' other tabs are discarded (needs the browser extension)
    int browserLinks = 0;      // browser profiles linked through the extension now (read only)
    bool contextLog = true;    // the work-context journal and "이어서 하기" (activity/context_journal.h)
    bool askNext = true;       // folding a pile after 10+ minutes of work asks for the next step
    int theme = 0;           // 0 as Windows (app mode), 1 light, 2 dark
    bool organizer = true;   // the edge organizer is on
    bool right = true;       // ... on the right edge
    std::wstring monitor;    // ... of this display (device name, common/displays.h)
    bool slide = true;       // ... its drawer slides out
    std::wstring memoDir;
    bool roundBullets = true;  // a memo's "- " list shown with round bullets
};

class GuideWindow {
public:
    enum class Tab { Settings, Usage };
    // `get` reads the settings as they are now; `set` applies them (whatever changed).
    GuideWindow(std::function<AppSettings()> get, std::function<void(const AppSettings&)> set)
        : get_(std::move(get)), set_(std::move(set)) {}
    ~GuideWindow();
    void Show(Tab tab = Tab::Usage);
    void Close();

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT msg, WPARAM wp, LPARAM lp);
    void Layout();
    void Paint(HDC dc);
    int HitAt(POINT p) const;  // a control's id (kHit*), or 0
    void Click(int hit);

    struct Step {
        std::wstring title, text;
        RECT badge{}, titleRect{}, textRect{};
    };
    struct Row {  // a setting: label and note on the left, its control on the right
        int hit;
        std::wstring label, note;
        RECT rect{}, control{};
        bool organizerOnly = false;
    };

    std::function<AppSettings()> get_;
    std::function<void(const AppSettings&)> set_;
    AppSettings s_;
    HWND hwnd_ = nullptr;
    UINT dpi_ = 96;
    SIZE size_{};
    Tab tab_ = Tab::Usage;
    std::vector<Step> steps_;
    std::vector<Row> rows_;
    std::vector<std::pair<int, RECT>> sections_;  // index into kSections, title rect
    std::vector<RECT> groups_;                    // each section's rows sit in one bordered group
    RECT tabsRect_{}, tabRects_[2]{}, sideRects_[2]{}, themeRects_[3]{}, folderRect_{}, folderButton_{};
    std::vector<DisplayInfo> displays_;  // as connected when the window was laid out
    std::vector<RECT> displayRects_;     // one button per display
    RECT identifyRect_{};                // "식별": each display shows its number
    RECT closeRect_{}, buttonRect_{}, tipRect_{}, tipTitleRect_{}, tipTextRect_{};
    int headerH_ = 0, contentTop_ = 0;
    int hover_ = 0;
};

}  // namespace wp
