// "되돌리기" toast: after something changes a pile (a window put in or taken out, a pile undone), a small note at
// the bottom of that display says what happened, with a 되돌리기 button, for 5 seconds (longer while the
// pointer is on it). It never takes focus. A new one replaces the last: only the latest change can be undone.
#pragma once

#include <windows.h>

#include <functional>
#include <string>

namespace wp {

// `at`: a point on the display it shows on (where the change happened).
void ShowUndoToast(const std::wstring& text, POINT at, std::function<void()> undo);
void CloseUndoToast();

}  // namespace wp
