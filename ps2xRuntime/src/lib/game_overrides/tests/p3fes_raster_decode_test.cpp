// Host test of p3fes_raster_decode.h against the per-pixel loop it replaces. From the repository root:
// g++ -std=gnu++20 -O2 ps2xRuntime/src/lib/game_overrides/tests/p3fes_raster_decode_test.cpp -o raster-test && ./raster-test
#include "../p3fes_raster_decode.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>

using namespace p3fes_raster_decode;
static uint32_t swizzledIndex(uint32_t x, uint32_t y, uint32_t logWidth)
{
    const uint32_t y1 = (y >> 1u) & 1u, y2 = (y >> 2u) & 1u;
    x ^= (y1 ^ y2) << 2u;
    const uint32_t nx = (x & 7u) | ((x >> 1u) & ~7u);
    const uint32_t ny = (y & 1u) | ((y >> 1u) & ~1u);
    return (y1 | (((x >> 3u) & 1u) << 1u)) | (nx << 2u) | (ny << (logWidth + 1u));
}
// decodeNativeRaster of p3fes_renderware.cpp up to fast19clean, for 4, 8 and 32 bits
static bool reference(const Layout &in, uint8_t *rgba)
{
    const uint32_t mask = (1u << (in.swizzledLogWidth + 2u)) - 1u;
    for (uint32_t y = 0; y < in.height; ++y)
        for (uint32_t x = 0; x < in.width; ++x)
        {
            const uint8_t *src = in.ram + in.pixels + y * in.stride;
            std::array<uint8_t, 4> color{};
            if (in.depth != 32)
            {
                uint32_t index;
                if (in.swizzled8 || in.swizzled4)
                {
                    const uint32_t s = swizzledIndex(x, y, in.swizzledLogWidth) & mask;
                    const uint64_t group = uint64_t(y & ~3u) * in.swizzledWidth;
                    const uint64_t at = uint64_t(in.pixels) + (in.swizzled8 ? group + s : (group + s) / 2u);
                    if (at >= in.ramSize) return false;
                    index = in.swizzled8 ? in.ram[at] : (s & 1u) ? in.ram[at] >> 4u : in.ram[at] & 15u;
                }
                else
                    index = in.depth == 8 ? src[x] : (x & 1) ? src[x >> 1] >> 4u : src[x >> 1] & 15u;
                if (in.depth == 8) index = (index & ~0x18u) | ((index & 0x08u) << 1u) | ((index & 0x10u) >> 1u);
                if (in.palette16)
                {
                    uint16_t v;
                    std::memcpy(&v, in.ram + in.palette + index * 2u, 2u);
                    color = {uint8_t((v & 31u) * 255u / 31u), uint8_t(((v >> 5u) & 31u) * 255u / 31u), uint8_t(((v >> 10u) & 31u) * 255u / 31u), uint8_t(v & 0x8000u ? 255u : 0u)};
                }
                else
                {
                    std::memcpy(color.data(), in.ram + in.palette + index * 4u, 4u);
                    color[3] = uint8_t(std::min(255u, uint32_t(color[3]) * 2u));
                }
            }
            else
            {
                std::memcpy(color.data(), src + x * 4u, 4u);
                color[3] = uint8_t(std::min(255u, uint32_t(color[3]) * 2u));
            }
            std::memcpy(rgba + (size_t(y) * in.width + x) * 4u, color.data(), 4u);
        }
    return true;
}

int main()
{
    std::mt19937 random(9);
    std::vector<uint8_t> ram(0x800000u);
    for (auto &b : ram) b = uint8_t(random());
    unsigned done = 0, refused = 0, shown = 0, compact = 0;
    for (unsigned round = 0; round < 6000; ++round)
    {
        Layout in;
        in.ram = ram.data();
        in.ramSize = uint32_t(ram.size());
        const unsigned kind = round % 5u; // 8 swizzled, 4 swizzled, 8, 4, 32
        in.depth = kind == 4u ? 32u : kind & 1u ? 4u : 8u;
        in.swizzled8 = kind == 0u;
        in.swizzled4 = kind == 1u;
        const bool power = random() % 3u != 0u;
        in.width = power ? 1u << (random() % 9u) : 1u + random() % 300u;
        in.height = power ? 1u << (random() % 9u) : 1u + random() % 300u;
        in.stride = (in.depth == 4u ? (in.width + 1u) / 2u : in.width * in.depth / 8u) + (random() % 2u ? 4u * (random() % 5u) : 0u);
        in.palette16 = random() % 4u == 0u;
        in.swizzledWidth = std::max(in.width, in.swizzled8 ? 16u : in.swizzled4 ? 32u : 1u);
        while ((1u << in.swizzledLogWidth) < in.swizzledWidth) ++in.swizzledLogWidth;
        in.palette = random() % 0x7FF000u & ~3u;
        in.pixels = round % 20u == 7u ? in.ramSize - 1u - random() % 9000u : random() % 0x600000u;
        if (random() % 3u == 0u) // opaque palettes, as most pictures have
            for (uint32_t i = 0; i < 256u; ++i) ram[in.palette + 4u * i + 3u] = 0x80;
        std::vector<uint8_t> a(size_t(in.width) * in.height * 4u, 0xEEu), b = a;
        uint8_t lowest = 7u;
        if (!decode(in, b.data(), lowest))
        {
            ++refused; // near the end of RAM: the general loop decides
            if (round % 20u != 7u) { std::printf("refused round %u\n", round); return 1; }
            continue;
        }
        if (!reference(in, a.data()) || a != b) { std::printf("MISMATCH round %u kind %u %ux%u\n", round, kind, in.width, in.height); return 1; }
        uint8_t expected = 255u;
        for (size_t i = 3; i < a.size(); i += 4) expected = std::min(expected, a[i]);
        if (expected != lowest) { std::printf("ALPHA round %u %u %u\n", round, expected, lowest); return 1; }
        std::vector<uint8_t> numbers(size_t(in.width) * in.height);
        uint32_t palette[256];
        uint8_t low = 9u;
        const bool taken = decodeNumbers(in, numbers.data(), palette, low);
        if (taken != (in.depth != 32u && in.width % 16u == 0u)) { std::printf("NUMBERS taken %d round %u\n", taken, round); return 1; }
        if (taken)
        {
            ++compact;
            for (size_t i = 0; i < numbers.size(); ++i)
                if (std::memcmp(&palette[numbers[i]], &a[i * 4u], 4u) != 0) { std::printf("NUMBERS differ round %u\n", round); return 1; }
            if (low != expected) { std::printf("NUMBERS alpha round %u\n", round); return 1; }
        }
        // A picture made ahead of time is used only while sourceHash stays the same: any change that shows must change it.
        uint64_t whole = 0u, again = 0u;
        if (!sourceHash(in, whole) || !sourceHash(in, again) || whole != again) { std::printf("HASH refused round %u\n", round); return 1; }
        for (unsigned poke = 0; poke < 4u; ++poke)
        {
            const uint32_t span = in.swizzled8 || in.swizzled4 ? in.swizzledWidth * (in.height + 3u) : in.stride * in.height;
            const uint32_t at = poke == 3u ? in.palette + random() % 1024u : in.pixels + random() % (span + 1u);
            if (at >= in.ramSize) continue;
            const uint8_t old = ram[at];
            ram[at] ^= uint8_t(1u + random() % 255u);
            std::vector<uint8_t> c(a.size());
            uint64_t changed = 0u;
            const bool readable = decode(in, c.data(), lowest) && sourceHash(in, changed);
            ram[at] = old;
            if (!readable) { std::printf("HASH unreadable round %u\n", round); return 1; }
            if (c != a) { ++shown; if (changed == whole) { std::printf("HASH missed a change, round %u\n", round); return 1; } }
        }
        ++done;
    }
    Layout big;
    big.ram = ram.data(); big.ramSize = uint32_t(ram.size()); big.width = 1024; big.height = 512; big.depth = 8; big.stride = 1024;
    big.swizzled8 = true; big.swizzledWidth = 1024; big.swizzledLogWidth = 10; big.pixels = 0x1000;
    std::vector<uint8_t> out(1024 * 512 * 4);
    uint8_t lowest;
    const auto time = [&](auto &&run) { const auto t = std::chrono::steady_clock::now(); for (int i = 0; i < 20; ++i) run(); return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count() / 20; };
    const double before = time([&] { reference(big, out.data()); uint8_t l = 255; for (size_t i = 3; i < out.size() && l; i += 4) l = std::min(l, out[i]); lowest = l; });
    const double after = time([&] { decode(big, out.data(), lowest); });
    std::vector<uint8_t> numbers(1024 * 512);
    uint32_t colours[256];
    std::printf("%u compact pictures, 1024 x 512 in %.2f ms\n", compact, time([&] { decodeNumbers(big, numbers.data(), colours, lowest); }));
    std::printf("PASS %u pictures, %u changes seen by the hash, %u left to the general loop. 1024 x 512: %.2f ms before, %.2f ms now (this PC)\n", done, shown, refused, before, after);
}
