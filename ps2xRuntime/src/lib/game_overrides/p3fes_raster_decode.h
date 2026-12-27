#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

// RenderWare raster in guest RAM -> RGBA8, a row at a time. The first bind of a texture runs this on the game thread: 40 to
// 60 ms for a full battle picture with the per-pixel loop it replaces, and every letter of a new text is a raster too.
// decode() answers false for what it does not cover (16 and 24 bit pixels, data that reaches past the end of RAM): the
// caller's general loop handles those. Same pixels: tests/p3fes_raster_decode_test.cpp.
namespace p3fes_raster_decode
{
    struct Layout
    {
        const uint8_t *ram = nullptr;
        uint32_t ramSize = 0u, pixels = 0u, palette = 0u;
        uint32_t width = 0u, height = 0u, stride = 0u, depth = 0u;
        bool palette16 = false;       // palette entries of 16 bits (1555)
        bool swizzled8 = false, swizzled4 = false;
        uint32_t swizzledWidth = 0u, swizzledLogWidth = 0u;
    };

    // GS alpha (0 to 0x80) to 0 to 0xFF.
    inline uint32_t doubleAlpha(uint32_t color)
    {
        return (color & 0xFFFFFFu) | std::min(255u, (color >> 24u) * 2u) << 24u;
    }

    inline uint32_t color1555(uint32_t v)
    {
        return ((v & 31u) * 255u / 31u) | (((v >> 5u) & 31u) * 255u / 31u) << 8u | (((v >> 10u) & 31u) * 255u / 31u) << 16u |
               ((v & 0x8000u) ? 0xFF000000u : 0u);
    }

    // Every byte of guest RAM that decode() looks at, and the layout, in one number: a texture made ahead of time is the
    // right one if this is still the same when the game draws it. False for a layout that decode() refuses.
    inline bool sourceHash(const Layout &in, uint64_t &hash)
    {
        const auto fits = [&in](uint64_t address, uint64_t size) { return address < in.ramSize && size <= in.ramSize - address; };
        if (in.ram == nullptr || in.width == 0u || in.height == 0u || in.width > 4096u || in.height > 4096u)
            return false;
        uint64_t bytes = 0u;
        uint32_t palette = 0u;
        if (in.depth == 32u)
            bytes = uint64_t(in.stride) * (in.height - 1u) + in.width * 4u;
        else if (in.depth == 8u || in.depth == 4u)
        {
            palette = (in.depth == 8u ? 256u : 16u) * (in.palette16 ? 2u : 4u);
            if (in.swizzled8 || in.swizzled4)
            {
                const uint64_t last = uint64_t((in.height - 1u) & ~3u) * in.swizzledWidth + (1u << (in.swizzledLogWidth + 2u)) - 1u;
                bytes = in.swizzled8 ? last + 1u : last / 2u + 1u;
            }
            else
                bytes = uint64_t(in.stride) * (in.height - 1u) + (in.depth == 8u ? in.width : (in.width + 1u) / 2u);
        }
        else
            return false;
        if (!fits(in.pixels, bytes) || (palette != 0u && !fits(in.palette, palette)))
            return false;
        uint32_t a = 2166136261u, b = 0x9E3779B9u;
        const auto word = [&a, &b](uint32_t w) {
            a = ((a << 5u) | (a >> 27u)) ^ w;
            b = b * 3u + w;
        };
        const auto mix = [&word](const uint8_t *data, uint32_t size) {
            uint32_t i = 0u, w = 0u;
            for (; i + 4u <= size; i += 4u)
            {
                std::memcpy(&w, data + i, 4u);
                word(w);
            }
            for (w = 0u; i < size; ++i)
                w = w << 8u | data[i] | 0x1000000u;
            word(w);
        };
        for (const uint32_t w : {in.pixels, in.palette, in.width, in.height, in.stride, in.depth, in.swizzledWidth, in.swizzledLogWidth,
                                 (in.palette16 ? 1u : 0u) | (in.swizzled8 ? 2u : 0u) | (in.swizzled4 ? 4u : 0u)})
            word(w);
        if (palette != 0u)
            mix(in.ram + in.palette, palette);
        mix(in.ram + in.pixels, static_cast<uint32_t>(bytes));
        hash = uint64_t(a) << 32u | b;
        return true;
    }

#if defined(__ARM_NEON)
    // Rows of palette numbers -> colours. Each returns the smallest colour as a number, whose top byte is the lowest alpha.
    inline uint32_t row8(const uint8_t *index, uint32_t width, const uint32_t *colors, uint32_t *out) // width a multiple of 16
    {
        uint32x4_t lowest = vdupq_n_u32(0xFFFFFFFFu);
        for (uint32_t x = 0u; x < width; x += 8u, index += 8, out += 8)
        {
            __builtin_prefetch(out + 24, 1);
            uint32_t a, b;
            std::memcpy(&a, index, 4u);
            std::memcpy(&b, index + 4, 4u);
            const uint32_t c0 = colors[a & 255u], c1 = colors[(a >> 8u) & 255u], c2 = colors[(a >> 16u) & 255u], c3 = colors[a >> 24u];
            out[0] = c0; out[1] = c1; out[2] = c2; out[3] = c3;
            const uint32_t c4 = colors[b & 255u], c5 = colors[(b >> 8u) & 255u], c6 = colors[(b >> 16u) & 255u], c7 = colors[b >> 24u];
            out[4] = c4; out[5] = c5; out[6] = c6; out[7] = c7;
        }
        out -= width;
        for (uint32_t x = 0u; x < width; x += 4u)
            lowest = vminq_u32(lowest, vld1q_u32(out + x));
        const uint32x2_t two = vpmin_u32(vget_low_u32(lowest), vget_high_u32(lowest));
        return vget_lane_u32(vpmin_u32(two, two), 0);
    }
    // The same for 16 colours, which fit into registers.
    struct Colors16
    {
        uint8x8x2_t plane[4];
        explicit Colors16(const uint32_t *colors)
        {
            const uint8x16x4_t all = vld4q_u8(reinterpret_cast<const uint8_t *>(colors));
            for (int i = 0; i < 4; ++i)
                plane[i] = {{vget_low_u8(all.val[i]), vget_high_u8(all.val[i])}};
        }
        void put(uint8x8_t index, uint8_t *out, uint8x8_t &lowest) const
        {
            uint8x8x4_t c;
            for (int i = 0; i < 4; ++i)
                c.val[i] = vtbl2_u8(plane[i], index);
            lowest = vmin_u8(lowest, c.val[3]);
            vst4_u8(out, c);
        }
    };
#endif

    // `out` holds width x height x 4 bytes. `lowestAlpha` is the smallest alpha of all pixels.
    inline bool decode(const Layout &in, uint8_t *out, uint8_t &lowestAlpha)
    {
        const auto fits = [&in](uint64_t address, uint64_t size) { return address < in.ramSize && size <= in.ramSize - address; };
        const uint32_t width = in.width, height = in.height;
        if (in.ram == nullptr || width == 0u || height == 0u || width > 4096u || height > 4096u)
            return false;
        if (in.depth == 32u)
        {
            if (in.swizzled8 || in.swizzled4 || in.stride < width * 4u || !fits(in.pixels, uint64_t(in.stride) * (height - 1u) + width * 4u))
                return false;
            uint32_t lowest = 255u;
            for (uint32_t y = 0u; y < height; ++y)
            {
                const uint8_t *src = in.ram + in.pixels + y * in.stride;
                for (uint32_t x = 0u; x < width; ++x, out += 4)
                {
                    uint32_t color;
                    std::memcpy(&color, src + x * 4u, 4u);
                    color = doubleAlpha(color);
                    lowest = std::min(lowest, color >> 24u);
                    std::memcpy(out, &color, 4u);
                }
            }
            lowestAlpha = static_cast<uint8_t>(lowest);
            return true;
        }
        if (in.depth != 8u && in.depth != 4u)
            return false;

        const uint32_t entries = in.depth == 8u ? 256u : 16u;
        if (!fits(in.palette, entries * (in.palette16 ? 2u : 4u)))
            return false;
        uint32_t colors[256];
        for (uint32_t i = 0u; i < entries; ++i)
        {
            // PAL8 palettes are in CSM1 order, PAL4 palettes are linear.
            const uint32_t from = in.depth == 8u ? (i & ~0x18u) | ((i & 0x08u) << 1u) | ((i & 0x10u) >> 1u) : i;
            if (in.palette16)
            {
                uint16_t packed;
                std::memcpy(&packed, in.ram + in.palette + from * 2u, 2u);
                colors[i] = color1555(packed);
            }
            else
            {
                uint32_t packed;
                std::memcpy(&packed, in.ram + in.palette + from * 4u, 4u);
                colors[i] = doubleAlpha(packed);
            }
        }
        uint8_t used[256] = {};

        if (in.swizzled8 || in.swizzled4)
        {
            const uint32_t mask = (1u << (in.swizzledLogWidth + 2u)) - 1u;
            const uint64_t lastGroup = uint64_t((height - 1u) & ~3u) * in.swizzledWidth;
            if (!fits(in.pixels, in.swizzled8 ? lastGroup + mask + 1u : (lastGroup + mask) / 2u + 1u))
                return false;
#if defined(__ARM_NEON)
            // Sixteen pixels of a row lie within 32 bytes (or half bytes): every fourth, the right eight two behind the left
            // eight, the odd pairs of rows one behind, and in every other pair of rows both halves of the eight are swapped.
            // 13 ms for a new portrait (512 x 512) with the loop below, on the Vita.
            if (width % 16u == 0u && width <= 1u << in.swizzledLogWidth && in.swizzledLogWidth < 12u)
            {
                const Colors16 colors16(colors);
                uint8x8_t least = vdup_n_u8(255u);
                uint32_t lowest = 0xFFFFFFFFu;
                alignas(16) uint8_t index[4096];
                for (uint32_t y = 0u; y < height; ++y, out += width * 4u)
                {
                    const uint32_t y1 = (y >> 1u) & 1u, flip = y1 ^ ((y >> 2u) & 1u);
                    const uint32_t start = (y & ~3u) * in.swizzledWidth + ((y & 1u) << (in.swizzledLogWidth + 1u));
                    if (in.swizzled8)
                    {
                        const uint8_t *src = in.ram + in.pixels + start;
                        for (uint32_t x = 0u; x < width; x += 16u, src += 32)
                        {
                            __builtin_prefetch(src + 96);
                            const uint8x8x4_t four = vld4_u8(src);
                            uint8x8_t left = four.val[y1], right = four.val[y1 + 2u];
                            if (flip)
                            {
                                left = vext_u8(left, left, 4);
                                right = vext_u8(right, right, 4);
                            }
                            vst1q_u8(index + x, vcombine_u8(left, right));
                        }
                        lowest = std::min(lowest, row8(index, width, colors, reinterpret_cast<uint32_t *>(out)));
                    }
                    else
                    {
                        const uint8_t *src = in.ram + in.pixels + start / 2u;
                        for (uint32_t x = 0u; x < width; x += 16u, src += 16)
                        {
                            uint8x8x2_t two = vld2_u8(src);
                            for (int i = 0; i < 2; ++i)
                            {
                                uint8x8_t v = y1 ? vshr_n_u8(two.val[i], 4) : vand_u8(two.val[i], vdup_n_u8(15u));
                                if (flip)
                                    v = vext_u8(v, v, 4);
                                colors16.put(v, out + (x + static_cast<uint32_t>(i) * 8u) * 4u, least);
                            }
                        }
                    }
                }
                for (int i = 0; i < 3; ++i)
                    least = vpmin_u8(least, least);
                lowestAlpha = in.swizzled8 ? static_cast<uint8_t>(lowest >> 24u) : vget_lane_u8(least, 0);
                return true;
            }
#endif
            // The place of a pixel within its group of four rows: one part from x and whether x is flipped by 4, one from y.
            static thread_local std::vector<uint32_t> columns;
            columns.resize(2u * width);
            for (uint32_t flip = 0u; flip < 2u; ++flip)
                for (uint32_t x = 0u; x < width; ++x)
                {
                    const uint32_t at = x ^ (flip << 2u);
                    columns[flip * width + x] = ((at >> 3u) & 1u) << 1u | ((at & 7u) | ((at >> 1u) & ~7u)) << 2u;
                }
            for (uint32_t y = 0u; y < height; ++y)
            {
                const uint32_t y1 = (y >> 1u) & 1u, y2 = (y >> 2u) & 1u;
                const uint32_t row = y1 | ((y & 1u) | ((y >> 1u) & ~1u)) << (in.swizzledLogWidth + 1u);
                const uint32_t *column = columns.data() + (y1 ^ y2) * width;
                const uint32_t group = (y & ~3u) * in.swizzledWidth;
                const uint8_t *src = in.ram + in.pixels + (in.swizzled8 ? group : group / 2u);
                if (in.swizzled8)
                    for (uint32_t x = 0u; x < width; ++x, out += 4)
                    {
                        const uint8_t index = src[(row | column[x]) & mask];
                        used[index] = 1u;
                        std::memcpy(out, &colors[index], 4u);
                    }
                else
                    for (uint32_t x = 0u; x < width; ++x, out += 4)
                    {
                        const uint32_t at = (row | column[x]) & mask, index = (src[at >> 1u] >> ((at & 1u) * 4u)) & 15u;
                        used[index] = 1u;
                        std::memcpy(out, &colors[index], 4u);
                    }
            }
        }
        else
        {
            const uint32_t rowBytes = in.depth == 8u ? width : (width + 1u) / 2u;
            if (in.stride < rowBytes || !fits(in.pixels, uint64_t(in.stride) * (height - 1u) + rowBytes))
                return false;
#if defined(__ARM_NEON)
            if (in.depth == 8u && width % 16u == 0u)
            {
                uint32_t lowest = 0xFFFFFFFFu;
                for (uint32_t y = 0u; y < height; ++y, out += width * 4u)
                    lowest = std::min(lowest, row8(in.ram + in.pixels + y * in.stride, width, colors, reinterpret_cast<uint32_t *>(out)));
                lowestAlpha = static_cast<uint8_t>(lowest >> 24u);
                return true;
            }
#endif
            for (uint32_t y = 0u; y < height; ++y)
            {
                const uint8_t *src = in.ram + in.pixels + y * in.stride;
                if (in.depth == 8u)
                    for (uint32_t x = 0u; x < width; ++x, out += 4)
                    {
                        used[src[x]] = 1u;
                        std::memcpy(out, &colors[src[x]], 4u);
                    }
                else
                    for (uint32_t x = 0u; x < width; ++x, out += 4)
                    {
                        const uint32_t index = (src[x >> 1u] >> ((x & 1u) * 4u)) & 15u;
                        used[index] = 1u;
                        std::memcpy(out, &colors[index], 4u);
                    }
            }
        }
        uint32_t lowest = 255u;
        for (uint32_t i = 0u; i < entries; ++i)
            if (used[i])
                lowest = std::min(lowest, colors[i] >> 24u);
        lowestAlpha = static_cast<uint8_t>(lowest);
        return true;
    }

    // The same picture as one number for each pixel and 256 colours (RGBA8): what is left to do is to put the pixels of a row side by
    // side. False for what is not a picture with a palette, or not in rows of 16 pixels.
    inline bool decodeNumbers(const Layout &in, uint8_t *out, uint32_t *palette, uint8_t &lowestAlpha)
    {
        const auto fits = [&in](uint64_t address, uint64_t size) { return address < in.ramSize && size <= in.ramSize - address; };
        const uint32_t width = in.width, height = in.height, entries = in.depth == 8u ? 256u : 16u;
        if (in.ram == nullptr || (in.depth != 8u && in.depth != 4u) || width == 0u || height == 0u || width > 4096u || height > 4096u || width % 16u != 0u ||
            !fits(in.palette, entries * (in.palette16 ? 2u : 4u)))
            return false;
        const bool swizzled = in.swizzled8 || in.swizzled4;
        if (swizzled)
        {
            const uint64_t last = uint64_t((height - 1u) & ~3u) * in.swizzledWidth + (1u << (in.swizzledLogWidth + 2u)) - 1u;
            if (width > 1u << in.swizzledLogWidth || in.swizzledLogWidth > 12u || !fits(in.pixels, in.swizzled8 ? last + 1u : last / 2u + 1u))
                return false;
        }
        else
        {
            const uint32_t rowBytes = in.depth == 8u ? width : width / 2u;
            if (in.stride < rowBytes || !fits(in.pixels, uint64_t(in.stride) * (height - 1u) + rowBytes))
                return false;
        }
        uint32_t lowest = 255u;
        for (uint32_t i = 0u; i < 256u; ++i)
        {
            if (i >= entries)
            {
                palette[i] = 0u;
                continue;
            }
            const uint32_t from = in.depth == 8u ? (i & ~0x18u) | ((i & 0x08u) << 1u) | ((i & 0x10u) >> 1u) : i;
            if (in.palette16)
            {
                uint16_t packed;
                std::memcpy(&packed, in.ram + in.palette + from * 2u, 2u);
                palette[i] = color1555(packed);
            }
            else
            {
                uint32_t packed;
                std::memcpy(&packed, in.ram + in.palette + from * 4u, 4u);
                palette[i] = doubleAlpha(packed);
            }
            lowest = std::min(lowest, palette[i] >> 24u);
        }
        for (uint32_t y = 0u; y < height; ++y)
        {
            uint8_t *const row = out + y * width;
            if (swizzled)
            {
                // see decode()
                const uint32_t y1 = (y >> 1u) & 1u, flip = y1 ^ ((y >> 2u) & 1u);
                const uint32_t start = (y & ~3u) * in.swizzledWidth + ((y & 1u) << (in.swizzledLogWidth + 1u));
                const uint8_t *src = in.ram + in.pixels + (in.swizzled8 ? start : start / 2u);
#if defined(__ARM_NEON)
                for (uint32_t x = 0u; x < width; x += 16u)
                {
                    __builtin_prefetch(src + 96);
                    uint8x8_t left, right;
                    if (in.swizzled8)
                    {
                        const uint8x8x4_t four = vld4_u8(src);
                        left = four.val[y1];
                        right = four.val[y1 + 2u];
                        src += 32;
                    }
                    else
                    {
                        const uint8x8x2_t two = vld2_u8(src);
                        left = y1 ? vshr_n_u8(two.val[0], 4) : vand_u8(two.val[0], vdup_n_u8(15u));
                        right = y1 ? vshr_n_u8(two.val[1], 4) : vand_u8(two.val[1], vdup_n_u8(15u));
                        src += 16;
                    }
                    if (flip)
                    {
                        left = vext_u8(left, left, 4);
                        right = vext_u8(right, right, 4);
                    }
                    vst1q_u8(row + x, vcombine_u8(left, right));
                }
#else
                for (uint32_t x = 0u; x < width; ++x)
                {
                    const uint32_t at = (x & ~15u) * 2u + (((x & 7u) ^ (flip * 4u)) * 4u) + ((x >> 3u) & 1u) * 2u + y1;
                    row[x] = in.swizzled8 ? src[at] : (src[at >> 1u] >> ((at & 1u) * 4u)) & 15u;
                }
#endif
            }
            else if (in.depth == 8u)
                std::memcpy(row, in.ram + in.pixels + y * in.stride, width);
            else
            {
                const uint8_t *src = in.ram + in.pixels + y * in.stride;
                for (uint32_t x = 0u; x < width; x += 2u, ++src)
                {
                    row[x] = *src & 15u;
                    row[x + 1u] = *src >> 4u;
                }
            }
        }
        if (lowest != 255u) // is that colour in the picture? Most have it in the first corner.
        {
            bool used[256] = {};
            uint32_t found = 255u;
            for (uint32_t y = 0u; y < height && found != lowest; ++y)
            {
                for (uint32_t x = 0u; x < width; ++x)
                    used[out[y * width + x]] = true;
                if ((y & 7u) == 7u || y + 1u == height || y == 0u)
                {
                    found = 255u;
                    for (uint32_t i = 0u; i < entries; ++i)
                        if (used[i])
                            found = std::min(found, palette[i] >> 24u);
                }
            }
            lowest = found;
        }
        lowestAlpha = static_cast<uint8_t>(lowest);
        return true;
    }
}
