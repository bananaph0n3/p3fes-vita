#pragma once

#include <cstdint>
#include <cstring>

// Counts when the world matrices of a frame tree were written, by the root of the tree. Two draws of a character with no
// write in between have the same bones, so the second one can take them over. Guest thread only.
namespace p3fes_pose_epoch
{
    inline uint32_t g_epochs[256]{};
    inline uint32_t &slot(uint32_t root) { return g_epochs[(root * 0x9E3779B1u) >> 24]; }
    // `frame` is any frame of the tree (+0xA0 its root).
    inline void written(const uint8_t *ram, uint32_t frame)
    {
        uint32_t root = 0u;
        if (frame != 0u && frame < 0x2000000u - 0xA4u)
            std::memcpy(&root, ram + frame + 0xA0u, 4u);
        ++slot(root);
    }
}
