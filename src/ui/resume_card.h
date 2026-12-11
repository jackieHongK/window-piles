// "이어서 하기" (docs/Context_Plan_v1.md A3): opening a pile that was put away a while ago, a small note at the top
// of its display says where the work stood — when it was last worked on, what was done, what is next, and the
// window used last. It never takes the focus and goes away by itself (it stays while the pointer is on it).
// Clicking the next step lets the user write it.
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
void ShowResumeCard(const ResumeSpec& spec, POINT at, std::function<void(const RECT&)> editNext);
void CloseResumeCard();

}  // namespace wp
