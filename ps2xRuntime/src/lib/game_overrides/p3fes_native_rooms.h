#pragma once

class PS2Runtime;

// 0x1B3E50 and 0x1B4720 draw one room of a field, first what is solid, then what lets something through. Around the drawing the
// room's own world gets the camera and the lights and gives them back. All of that happens here, in the same order, without a
// call for each step. The parts themselves are drawn by the functions that did it before.
// P3FES_NATIVE_ROOMS=0 turns it off.
namespace p3fes_native_rooms
{
    bool install(PS2Runtime &runtime);
    void setEnabled(bool enabled);
    void logCounters();
}
