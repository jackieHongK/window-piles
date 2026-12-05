#include "wordmark.h"

#include "common/canvas.h"

namespace wp {

namespace {
constexpr wchar_t kName[] = L"Sideck";
}  // namespace

SIZE WordmarkSize(int height) { return MeasureUiText(kName, height, true); }

void DrawWordmark(Canvas& c, int x, int y, int height, COLORREF color) {
    SIZE s = WordmarkSize(height);
    c.Text(kName, {x, y, x + s.cx, y + s.cy}, color, height, true, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOCLIP);
}

}  // namespace wp
