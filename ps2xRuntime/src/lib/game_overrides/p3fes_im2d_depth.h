#pragma once

#include <algorithm>
#include <cstdint>

namespace p3fes_im2d
{
// Adapt the title's screen-depth values at the RenderWare/native boundary.
// GPU backends consume a normalized depth; they never receive GS integers.
inline float inverseDepthRange(uint64_t zbuf)
{
    switch ((zbuf >> 24u) & 0xFu)
    {
    case 2u: case 10u: return 1.0f / 65535.0f;
    case 1u: return 1.0f / 16777215.0f;
    default: return 1.0f / 4294967295.0f;
    }
}

inline float normalizedDepth(float depth, float inverseRange)
{
    return std::clamp(depth * inverseRange, 0.0f, 1.0f);
}

inline bool between(float v, float a, float b) { return a <= b ? v >= a && v <= b : v >= b && v <= a; }
// May the triangles (a,b,c) and (a,c,d) be one draw? b and d must lie inside the box of a and c, in place and in texture,
// so that both have the same box, and on different sides of the diagonal, so that no pixel belongs to both.
template<class Vertex>
inline bool spriteJoins(const Vertex &a, const Vertex &b, const Vertex &c, const Vertex &d)
{
    const float x = c.x - a.x, y = c.y - a.y;
    const float sideB = x * (b.y - a.y) - y * (b.x - a.x), sideD = x * (d.y - a.y) - y * (d.x - a.x);
    return between(b.x, a.x, c.x) && between(b.y, a.y, c.y) && between(b.u, a.u, c.u) && between(b.v, a.v, c.v) &&
        between(d.x, a.x, c.x) && between(d.y, a.y, c.y) && between(d.u, a.u, c.u) && between(d.v, a.v, c.v) &&
        ((sideB <= 0.0f && sideD >= 0.0f) || (sideB >= 0.0f && sideD <= 0.0f));
}
}
