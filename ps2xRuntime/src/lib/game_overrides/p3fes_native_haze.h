#pragma once

#include <cstdint>

class PS2Runtime;

// The haze sprites of Tartarus. 0x34ABC0, 0x34A1D0 and 0x34A590 walk a list of sprites and draw each with 0x348DA0: first its
// shape into the picture's alpha only, then the picture itself through that alpha, a little moved. The guest sets the same
// states and textures around every one of them. Here they are set once per list, and once more at the end as the guest leaves
// them. P3FES_NATIVE_HAZE=0 turns it off.
namespace p3fes_native_haze
{
    // What the renderer does for this module (p3fes_renderware.cpp).
    struct Draw
    {
        // Takes texture and states for a pass (0 shape, 1 picture) from guest memory as they are now. False: the guest has to draw.
        bool (*prepare)(uint8_t *ram, int pass, bool alphaOnly);
        // Four corners, six indices into them, one colour (r in the lowest byte). The depth is the one at 0x960088.
        void (*submit)(int pass, const float (&xy)[4][2], const float (&uv)[4][2], uint32_t colour, const uint8_t (&order)[6]);
    };
    bool install(PS2Runtime &runtime, const Draw &draw);
    void setEnabled(bool enabled);
    void logCounters();

    // 0x4D6B90 (1, raster) for a raster in graphics memory that has its place there, such as the picture itself: everything
    // the guest function writes but the packet. Only while packets are left out. False: nothing was changed.
    bool bindGsRaster(uint8_t *ram, uint32_t raster);
}
