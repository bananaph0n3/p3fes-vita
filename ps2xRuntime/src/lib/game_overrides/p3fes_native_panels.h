#pragma once

#include <cstdint>

class PS2Runtime;

// The panels, the command wheel and the other 2-D parts of a fight, native:
//   0x21D950  one colour for the four corners of a sprite
//   0x21D8E0  a rectangle as the four corners of a sprite
//   0x21D890  the four corners themselves
//   0x22DF10  the panel of one party member: up to 17 sprites
// These parts draw every sprite as two triangles, (0,1,2) and (0,2,3). spritePairs(): both become one draw (see
// im2dHalf in p3fes_renderware.cpp), which halves what the drawing thread has to sort, place and send.
// P3FES_NATIVE_PANELS=0 turns all off.
namespace p3fes_native_panels
{
    struct Pairs { uint64_t first = 0u, joined = 0u, apart = 0u, whole = 0u; };
    bool install(PS2Runtime &runtime);
    void setEnabled(bool enabled);
    bool spritePairs();
    // Draws the sprite with the four corners at `corners` like the game's two calls. From p3fes_renderware.cpp.
    using SpriteDraw = void (*)(uint8_t *ram, uint32_t corners);
    void setSpriteDraw(SpriteDraw draw);
    Pairs &pairs(); // counters
    void logCounters();
}
