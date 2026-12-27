#pragma once

#include <cstdint>

class PS2Runtime;

// RenderWare's collision queries against a geometry (0x461EA0 a line, 0x462BB0 a sphere). Most of them touch nothing and
// then leave nothing behind. These hooks find that out first, with a margin for rounding, and only hand the others to the
// guest code. A wrong "maybe" costs time, never a different result.
// P3FES_NATIVE_COLLISION=0 turns it off, =verify runs the guest every time and counts hits that the check ruled out.
namespace p3fes_native_collision
{
    bool install(PS2Runtime &runtime);
    void forget(uint32_t geometry); // it goes away or changes
    void logCounters();
}
