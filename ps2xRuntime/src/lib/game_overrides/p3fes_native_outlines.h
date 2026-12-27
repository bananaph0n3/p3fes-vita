#pragma once

class PS2Runtime;

// The outlines of the character cut-ins (H_CutInDraw 0x10F6C0: the face in the frame while somebody talks over the radio in Tartarus,
// up to 80 layers) are curves. The game cuts every curve into short lines anew for every picture, with a function that calls itself for
// each half and fetches a place in the list for each point: 5 to 8 ms a frame on the Vita (first logs of the story bot).
//   0x4ABA20  (list of points, the 4 corners of a curve, how often it may be halved): same points in the same order
// The list grows once by what a curve needs, the game made it a quarter longer again and again.
// P3FES_NATIVE_OUTLINES=0 turns it off.
namespace p3fes_native_outlines
{
bool install(PS2Runtime &runtime);
void logCounters();
}
