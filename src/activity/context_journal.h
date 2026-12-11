// Context journal (docs/Context_Plan_v1.md A4): per pile, what was used while it was being worked on — which
// window, how long, its title and (for a browser) the page — plus folds, opens and notes. It is what a summary
// of "where was I" is made from, by the user's eye or, later, by an AI connection.
//
// Append-only, one JSON object per line, one file per pile:
//   %LOCALAPPDATA%\WindowPiles\context\<pile id>.jsonl
//   {"at":<unix s>,"t":"focus","sec":95,"app":"chrome.exe","title":"…","url":"…","free":true}
//   {"at":<unix s>,"t":"fold"|"open"|"interrupt"|"note","text":"…"}
// Only on this PC; files untouched for 14 days are deleted. Turned off in 설정 (작업 맥락 기록): nothing is written.
#pragma once

#include <string>

namespace wp::context {

bool Enabled();
void SetEnabled(bool on);

struct Focus {
    int sec = 0;
    std::wstring app;    // exe file name
    std::wstring title;  // window title when it lost the focus
    std::wstring url;    // a browser's page (from the extension), if known
    bool free = false;   // the window is in no pile (used while this pile was being worked on)
};

void AppendFocus(int pileId, const Focus& f);
void AppendEvent(int pileId, const char* type, const std::wstring& text = {});
// Deletes journals not written for 14 days. Called once at start.
void Prune();

}  // namespace wp::context
