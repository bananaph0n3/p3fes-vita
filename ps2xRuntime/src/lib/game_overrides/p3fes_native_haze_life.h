#pragma once

class PS2Runtime;

// 0x349450 (state, sprites): a frame in the life of the haze sprites of Tartarus. Each gets its size, its strength and its age,
// and a new place when it has lived long enough. The strength is worked out in double precision, which the PS2 can only do in
// software. P3FES_NATIVE_HAZE_LIFE=0 turns it off.
namespace p3fes_native_haze_life
{
    bool install(PS2Runtime &runtime);
    void setEnabled(bool enabled);
    void logCounters();
}
