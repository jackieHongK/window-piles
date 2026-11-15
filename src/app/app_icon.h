// The Olive Deck mark, drawn in code (also baked into the exe's .ico by make_icon): Sideck at work -- a paper
// tile for the desktop with the walnut drawer docked on its right edge, its bookmark handle sticking out, and
// pile cards stacked down it, the top one in Nocellara Green. Flat colors with volume (gradients, highlights,
// soft shadows). Icon sizes (<= 32 px, incl. the tray) use two thicker cards and a plain handle.
#pragma once

#include <windows.h>

namespace wp {

class Canvas;

// Color mark drawn into `c` at (x, y), size × size px.
void DrawMark(Canvas& c, int x, int y, int size);
// Color app icon (tray, balloons, windows).
HICON MakeAppIcon(int size);

}  // namespace wp
