// g++ -std=gnu++20 -msse4.1 <this file> && ./a.out
#include "../p3fes_im2d_vertex.h"
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <random>

uint8_t reference(float value)
{
    if (!std::isfinite(value))
        return 0u;
    const float clamped = std::clamp(value, 0.0f, 255.0f);
    const int whole = static_cast<int>(clamped);
    return static_cast<uint8_t>(whole + (clamped - static_cast<float>(whole) >= 0.5f ? 1 : 0));
}

int main()
{
    std::mt19937 rng(1);
    const float special[]{0.f, -0.f, 0.5f, 0.49999997f, 254.5f, 254.49998f, 255.f, 255.5f, 1e30f, -1e30f, INFINITY, -INFINITY, NAN, 1e-40f, 127.5f, -0.4f};
    for (int round = 0; round < 2000000; ++round)
    {
        float in[16]{}, xyz[3], uv[2];
        for (float &f : in)
            f = rng() % 4u == 0u ? special[rng() % std::size(special)] : std::uniform_real_distribution<float>(-20.f, 280.f)(rng);
        uint8_t color[4];
        p3fes_im2d::readVertex(reinterpret_cast<const uint8_t *>(in), xyz, uv, color);
        assert(std::memcmp(xyz, in, 12u) == 0);
        for (int i = 0; i < 3; ++i) assert(p3fes_im2d::finiteBits(xyz + i) == std::isfinite(in[i]));
        for (int i = 0; i < 2; ++i) assert(std::isfinite(in[4 + i]) ? uv[i] == in[4 + i] : uv[i] == 0.f);
        for (int i = 0; i < 4; ++i) assert(color[i] == reference(in[8 + i]));
    }
    std::puts("PASS");
}
