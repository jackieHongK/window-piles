// The "Sideck" name as the product family writes it: the UI font, semibold (as the KVM app's brand row,
// next to the accent mark). No outlined lettering, so there is nothing to regenerate.
#pragma once

#include <windows.h>

namespace wp {

class Canvas;

// Size in px of the name set at `height` px.
SIZE WordmarkSize(int height);
// Draws it with its top-left at (x, y).
void DrawWordmark(Canvas& c, int x, int y, int height, COLORREF color);

}  // namespace wp
