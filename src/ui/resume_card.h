// "멈춘 곳" (docs/Context_Plan_v1.md A3): opening a pile that was put away a while ago, a small note at the top of
// its display reminds where the work stopped — when, the 이어서 할 일 written then (and the one before), and the
// window used last. Nothing to do with it: the pile is already open. It never takes the focus and goes away by
// itself (it stays while the pointer is on it). Clicking 이어서 할 일 changes it; clicking the last window brings
// that window to the front.
#pragma once

#include <windows.h>

#include <functional>
#include <string>

namespace wp {

struct ResumeSpec {
    std::wstring pileName;
    COLORREF color = 0;
    std::wstring when;  // "어제 오후 5:42"
    std::wstring done, next;
    std::wstring lastApp, lastTitle;
};

// `at`: a point on the display it shows on. `editNext`: the next step was clicked (the note is gone by then);
// gets the screen rect the next step was drawn in.
// `openLast`: the last window was clicked.
void ShowResumeCard(const ResumeSpec& spec, POINT at, std::function<void(const RECT&)> editNext,
                    std::function<void()> openLast);
void CloseResumeCard();

}  // namespace wp
