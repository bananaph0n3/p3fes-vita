#pragma once
#include <cstdint>

class PS2Runtime;

// RenderWare hierarchy, sector and mesh setup.
//
//   0x465930  RpHAnimHierarchyAttach's callback: for every frame of a clump it compares the frame's id with all nodes
//             of the hierarchy (142 x 142 for a character), 60 ms when a persona appears. Native: the node ids are
//             sorted once. Writes the same words: the frame into every node with its id (+0xC), then the frame is
//             marked dirty as 0x4CB270 does (its flags, the root's flags and the dirty list at 0x96012C).
//   0x4BCA00  mipmap K of one texture over one world sector: it looks at every triangle for that texture, 280 ms for
//             all textures of a battle arena. Native: a sector without a triangle of the texture is left at once,
//             which changes nothing in memory. Any other sector runs the guest function.
//
//   0x4965A0  mesh triangle comparator called indirectly by guest qsort.
//   0x4967A0  greedy disjoint triangle passes using the guest allocator and guest scratch buffers.
// P3FES_NATIVE_SETUP=0 turns all off.
namespace p3fes_native_setup
{
    bool materialAlphaKey(const uint8_t *ram, uint32_t material, int &key);
    bool install(PS2Runtime &runtime);
    void logCounters();
}
