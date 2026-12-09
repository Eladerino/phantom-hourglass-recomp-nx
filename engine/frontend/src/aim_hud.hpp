// What the touch screen's pointers look like, drawn over the game (both games): Button actions' pointer (pointer.hpp)
// and, with the item-aware aiming, the item's reticle, its aim line, range and path. Made of GlPresenter::fill
// rectangles only, placed through from_ds (layout.hpp), on the bottom screen as shown.
#pragma once

#include "layout.hpp"

namespace ntr {

class GlPresenter;

// Button actions' pointer: a ring with a dot, dark edged, at (x, y) on the touch screen drawn at `bottom` (`extra`:
// its wide pixels each side; x in -extra..255 + extra, DS pixels).
void draw_reticle(GlPresenter& gl, const Rect& bottom, int extra, float x, float y);

}  // namespace ntr
