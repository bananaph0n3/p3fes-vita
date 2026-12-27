#pragma once

#include <cstdint>

class PS2Runtime;

// Small things the game does every frame, native:
//   0x4CF3B0  (frame, inherited flags): world matrices of a frame tree (RenderWare's hierarchy sync)
//   0x4B7240  RtAnimInterpolatorAddAnimTime, for the usual case: compressed RpHAnim keys or six values, no loop, no
//             callback due
//   0x4CB6E0  RwFrameForAllChildren, when it looks for the frame with an id (callback 0x315010)
//   0x51DB00  sceSkSsSOUND_Control: 0x108BC0 sends the same command to the IOP every frame. Only one in 30 goes out
//   0x193EC0  kwlnTaskUpdate, what the game does around every task of its own
// P3FES_NATIVE_FRAMES=0 turns all off.
namespace p3fes_native_frames
{
    bool install(PS2Runtime &runtime);
    void setQuickTrees(bool on);   // the walk through frame trees that keeps the matrices in the vector unit
    void setQuickDirty(bool on);   // the same for the moved frames at every camera begin
    void setEnabled(bool enabled); // the frame search, the animations of six values and the tasks
    void logCounters();
uint32_t fighterFrames(); // counts on while a fight is on screen
uint32_t fighterSteps();  // counts on while somebody walks in it
}
