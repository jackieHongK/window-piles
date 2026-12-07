// "다 끝났어요, 창 모두 닫기": asks before a pile's windows are closed. Closing can't be undone, so it says what
// will close (each app with its icon and how many windows), warns that a browser's windows take their tabs
// with them, and the safe answer is the easy one (Esc, a click elsewhere, Enter: 취소).
#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace wp {

struct CloseAllApp {
    HICON icon = nullptr;  // borrowed from the app's window
    std::wstring name;
    int windows = 0;
};

struct CloseAllSpec {
    std::wstring pileName;
    COLORREF color = 0;
    std::vector<CloseAllApp> apps;  // most windows first
    int total = 0;
    std::wstring browser;  // a browser among them ("크롬"): its tabs close with its windows
};

// Blocks until answered. True: close them.
bool ConfirmCloseAll(const CloseAllSpec& spec, POINT anchor);

}  // namespace wp
