#pragma once

#include <cstdint>

class PS2Runtime;

// 0x4D4350 _rwDMAHandler works off RenderWare's list of finished packets. While the native renderer draws, nobody looks at
// what the packets put on the PS2's graphics chip, so they are not sent: only the bookkeeping of the list happens (picture
// flips, reference counts, callbacks, links). P3FES_CUT_DMA=0 sends everything as before.
namespace p3fes_native_packets
{
    bool install(PS2Runtime &runtime);
    void setEnabled(bool enabled);
    // Something reads the graphics memory of the PS2 (a movie decoded by the game): packets go out again for a while.
    void graphicsMemoryNeeded();
    // True: packets are left out now, so code that only fills one need not run.
    bool cut();
    // 0x4D6B90 _rwSkySetRenderState without its packet: the words in memory that RenderWare and the native renderer read.
    // Not for state 1 (texture). False: a case for the guest function, nothing was changed.
    bool renderState(uint8_t *ram, uint32_t state, uint32_t value, int &result);
    void logCounters();
}
