// Quick rename right on the pile's title bar: a small input placed over the title text.
// Enter or clicking elsewhere saves, Esc cancels. Color changes stay in the "이름·색 바꾸기" popover.
#pragma once

#include <windows.h>

#include <functional>
#include <string>

namespace wp {

// `screenRect`: where the input goes (the title text area). Blocks until done.
// `preview` gets the text as it is typed. Returns true and fills `out` (trimmed) when saved.
bool InlineRename(const RECT& screenRect, const std::wstring& current, UINT dpi,
                  const std::function<void(const std::wstring&)>& preview, std::wstring& out);

// The same input for a line of text (a pile's 이어서 할 일): longer, in the regular weight, with a title over it
// (`label`, after a dot in `dotColor` when set) and a muted line under it (`hint`: an example, the keys). With a
// label, `screenRect` gives the place and width; the box is as tall as it needs.
struct InlineEditOptions {
    int maxLength = 40;
    std::wstring label, hint;
    bool dot = false;
    COLORREF dotColor = 0;
    bool bold = true;
};
bool InlineEdit(const RECT& screenRect, const std::wstring& current, UINT dpi,
                const std::function<void(const std::wstring&)>& preview, std::wstring& out,
                const InlineEditOptions& options);

}  // namespace wp
