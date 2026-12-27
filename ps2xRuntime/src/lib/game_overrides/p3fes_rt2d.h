#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

// The shapes of RenderWare's Rt2d library, which the game uses for the character cut-ins (H_CutInDraw, 0x10F6C0): a
// portrait of up to 80 layers, each an outline of lines and curves filled with one colour or a texture. The guest code
// flattens the outline and hands it to a VU1 pipeline through globals. The Vita only has a VU1 interpreter: 80 ms per
// frame, for a picture that the native renderer never showed. Here the same strip is built from the same globals.
//
// Formulas: 0x470E10 (what the filled strip sends to VU1), 0x4A6630 (the library's own CPU version of the fill) and
// 0x4ACE80 (the same for the stroke).
namespace p3fes_rt2d
{
    constexpr uint32_t kFillPipeline = 0x0095F050u, kStrokePipeline = 0x0095F040u; // pointers to the RxPipelines
    constexpr uint32_t kMatrixStack = 0x0095EDF0u, kMatrixIndex = 0x0095EE70u;     // CTM
    constexpr uint32_t kMetric = 0x0095EF70u;                                      // x, y, width, height of the 2D space
    constexpr uint32_t kBase = 0x0095EDB0u; // matrix from the units of the CTM to those of kMetric. The game asks for 640 x 448
                                            // and then sets the camera, which puts the metric back to aspect x 1.
    constexpr uint32_t kBrush = 0x0095EF88u, kFirst = 0x0095EF98u, kLast = 0x0095EF9Cu, kInset = 0x0095EFA0u,
                       kLength = 0x0095EFA4u, kMinX = 0x0095EFACu, kMinY = 0x0095EFB0u, kScaleU = 0x0095EFBCu,
                       kScaleV = 0x0095EFC0u, kCount = 0x0095EFC4u, kRepeated = 0x0095EFC8u;
    constexpr uint32_t kPointSize = 24u; // type, x, y, normal x, normal y, distance along the outline
    constexpr uint32_t kMaxPoints = 4096u;

    struct Vertex
    {
        float x, y, u, v; // pixels of a width x height picture, y down
        std::array<float, 4> color; // 0 to 255
    };

    inline uint32_t word(const uint8_t *ram, uint32_t address)
    {
        uint32_t value;
        std::memcpy(&value, ram + address, sizeof(value));
        return value;
    }

    inline float real(const uint8_t *ram, uint32_t address)
    {
        float value;
        std::memcpy(&value, ram + address, sizeof(value));
        return value;
    }

    // Fills `strip` with the triangle strip of the current shape. False when the globals make no sense.
    inline bool buildStrip(const uint8_t *ram, uint32_t ramSize, bool stroke, float width, float height, std::vector<Vertex> &strip)
    {
        const auto valid = [ramSize](uint32_t address, uint64_t size) {
            return address >= 0x1000u && !(address & 3u) && address < ramSize && size <= ramSize - address;
        };
        strip.clear();
        const uint32_t brush = word(ram, kBrush), first = word(ram, kFirst), last = word(ram, kLast), index = word(ram, kMatrixIndex);
        uint32_t count = word(ram, kCount);
        if (stroke)
            count -= word(ram, kRepeated); // points sent twice, where a long outline continues in the next VU1 batch
        if (!valid(brush, 0x74u) || count < 2u || count > kMaxPoints || index >= 32u)
            return false;
        const uint32_t points = stroke ? count : count / 2u, matrix = word(ram, kMatrixStack + 4u * index);
        if (!valid(matrix, 0x40u) || !valid(first, uint64_t(points) * kPointSize))
            return false;
        if (!stroke && (!valid(last, kPointSize) || last < 0x1000u + (points - 1u) * kPointSize))
            return false;

        const float metricX = real(ram, kMetric), metricY = real(ram, kMetric + 4u);
        const float scaleX = width / real(ram, kMetric + 8u), scaleY = height / real(ram, kMetric + 12u);
        // A repeated point has no direction. Its normal is then a huge number on the PS2, which has no NaN, and vanishes when
        // the inset is 0. Read as IEEE it can be a NaN, which would survive the multiplication.
        const auto normal = [ram](uint32_t address) {
            uint32_t bits = word(ram, address);
            return (bits & 0x7FFFFFFFu) > 0x40000000u ? 0.0f : real(ram, address); // a real one is at most 1 long
        };
        const float inset = real(ram, kInset), half = real(ram, brush + 0x70u), minX = real(ram, kMinX), minY = real(ram, kMinY);
        const float scaleU = real(ram, kScaleU), scaleV = real(ram, kScaleV), length = real(ram, kLength);
        bool good = std::isfinite(scaleX) && std::isfinite(scaleY);
        // The brush has a colour and a texture coordinate per corner, stored as value and difference along u:
        // row +0x00/+0x18 (colour) and +0x10/+0x28 (texture) for v = 1, row +0x30/+0x48 and +0x40/+0x58 for v = 0.
        const auto add = [&](float x, float y, float u, float v) {
            const float cx = real(ram, matrix) * x + real(ram, matrix + 0x10u) * y + real(ram, matrix + 0x30u);
            const float cy = real(ram, matrix + 4u) * x + real(ram, matrix + 0x14u) * y + real(ram, matrix + 0x34u);
            const float px = real(ram, kBase) * cx + real(ram, kBase + 0x10u) * cy + real(ram, kBase + 0x30u);
            const float py = real(ram, kBase + 4u) * cx + real(ram, kBase + 0x14u) * cy + real(ram, kBase + 0x34u);
            const auto mix = [&](uint32_t offset) {
                const float low = real(ram, brush + 0x30u + offset) + real(ram, brush + 0x48u + offset) * u;
                const float high = real(ram, brush + offset) + real(ram, brush + 0x18u + offset) * u;
                return low + (high - low) * v;
            };
            Vertex out;
            out.x = (px - metricX) * scaleX;
            out.y = height - (py - metricY) * scaleY;
            out.color = {mix(0u), mix(4u), mix(8u), mix(12u)};
            out.u = mix(0x10u);
            out.v = mix(0x14u);
            good = good && std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.u) && std::isfinite(out.v);
            strip.push_back(out);
        };
        strip.reserve(2u * points);
        const auto unit = [](float value) { return std::isfinite(value) ? value : 0.0f; }; // an outline without width or length
        for (uint32_t i = 0u; i < points; ++i)
        {
            const uint32_t a = first + i * kPointSize;
            if (stroke)
            {
                const float u = unit(real(ram, a + 20u) / length);
                for (const float side : {-(half + inset), half - inset})
                    add(real(ram, a + 4u) + normal(a + 12u) * side, real(ram, a + 8u) + normal(a + 16u) * side, u, side < 0.0f ? 1.0f : 0.0f);
                continue;
            }
            for (const uint32_t point : {a, last - i * kPointSize}) // from both ends to the middle
            {
                const float x = real(ram, point + 4u) - normal(point + 12u) * inset, y = real(ram, point + 8u) - normal(point + 16u) * inset;
                add(x, y, unit((x - minX) * scaleU), unit((y - minY) * scaleV));
            }
        }
        if (!good)
            strip.clear();
        return good;
    }
}
