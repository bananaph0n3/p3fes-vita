#pragma once
class PS2Runtime;

// A letter that is not in the game's glyph cache is unpacked bit by bit and its 1,024 points are put into the texture one after
// the other. A new line of a dialogue brings up to twenty of them in one frame, which cost the Vita about 20 ms. Native:
//   0x3B47B0  (to, letter, -, font): unpacks one letter
//   0x3B3F90  (glyph, points, palette): puts the points in the order of the texture
// P3FES_NATIVE_GLYPHS=0 turns it off.
namespace p3fes_native_glyphs
{
bool install(PS2Runtime &runtime);
void setEnabled(bool enabled);
}
