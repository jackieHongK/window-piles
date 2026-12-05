// The Sideck mark, drawn in code (also baked into the exe's .ico by make_icon): the product family's flat
// accent tile (theme::kPrimary, as the KVM app's brand square) with a stack of cards on it, the piles.
// Icon sizes (<= 32 px, incl. the tray) use two thicker cards.
#pragma once

#include <windows.h>

namespace wp {

class Canvas;

// Color mark drawn into `c` at (x, y), size × size px.
void DrawMark(Canvas& c, int x, int y, int size);
// Color app icon (tray, balloons, windows).
HICON MakeAppIcon(int size);

}  // namespace wp
