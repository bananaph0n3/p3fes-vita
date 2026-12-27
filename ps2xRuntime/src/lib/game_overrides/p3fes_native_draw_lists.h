#pragma once

class PS2Runtime;

// 0x1A7B50, 0x1A7FC0 and 0x1A8140 draw a clump: the first its solid parts, the others those that let something through. They
// walk several lists of parts and set the same four render states before each list, whether it holds anything or not. Here a
// state is only set when something is about to be drawn, and what the game set last is set at the end.
// P3FES_NATIVE_DRAW_LISTS=0 turns it off.
namespace p3fes_native_draw_lists
{
    bool install(PS2Runtime &runtime);
    void setEnabled(bool enabled);
    void logCounters();
}
