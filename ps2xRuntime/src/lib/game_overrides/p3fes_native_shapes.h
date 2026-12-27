#pragma once

#include <cstdint>
class PS2Runtime;

// The game's 2-D animations (Rt2dAnim files: the change of the time of day, lines that shoot in, wipes) hold their shapes as
// curves. Every time such a file is loaded, the game cuts each shape into triangles and joins those to strips. On the Vita that
// stopped the picture for 0.2 to 0.4 s, for example right before the screen turns blue for a loading time. Native:
//   0x4B0FA0  (list of points, number of triangles, indices): the cutting, same triangles in the same order
//   0x493710  RpGeometryCreate, for these shapes only: plain triangles instead of strips (nothing here draws the strips)
// P3FES_NATIVE_SHAPES=0 turns it off.
namespace p3fes_native_shapes
{
bool install(PS2Runtime &runtime);
void setEnabled(bool enabled);
}
