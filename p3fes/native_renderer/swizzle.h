#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace p3fes::native_renderer::detail
{
// The Vita's GPU reads textures line by line (linear) or in small squares (swizzled: the bits of x and y take turns in the
// address, y first). Its texture cache holds squares: with lines, a wall seen from the side or far away misses it for nearly
// every pixel. The pixels are the same. Not for the larger ones: those are portraits and other pictures shown about as large
// as they are, and they come while somebody talks.
inline bool canSwizzle(std::uint32_t width, std::uint32_t height)
{
    const auto fits = [](std::uint32_t v) { return v >= 8u && v <= 256u && (v & (v - 1u)) == 0u; };
    return fits(width) && fits(height);
}

// Pixels of one byte, straight into the GPU's memory: 16 bytes for each square of 4 x 4.
inline void swizzle8(const std::uint8_t *in, std::uint32_t width, std::uint32_t height, std::uint8_t *out)
{
    std::uint32_t xMask = 0u, yMask = 0u, bit = 1u;
    for (std::uint32_t w = width, h = height; w > 1u || h > 1u;)
    {
        if (h > 1u)
        {
            yMask |= bit;
            bit <<= 1u;
            h >>= 1u;
        }
        if (w > 1u)
        {
            xMask |= bit;
            bit <<= 1u;
            w >>= 1u;
        }
    }
    const std::uint32_t xs = xMask & ~15u, ys = yMask & ~15u;
    std::uint32_t row = 0u;
    for (std::uint32_t y = 0u; y < height; y += 4u, row = (row - ys) & ys)
    {
        const std::uint8_t *a = in + static_cast<std::size_t>(y) * width, *b = a + width, *c = b + width, *d = c + width;
        std::uint32_t column = 0u;
#if defined(__ARM_NEON)
        for (std::uint32_t x = 0u; x < width; x += 8u)
        {
            __builtin_prefetch(a + x + 64u);
            __builtin_prefetch(b + x + 64u);
            __builtin_prefetch(c + x + 64u);
            __builtin_prefetch(d + x + 64u);
            const uint8x8x2_t ab = vzip_u8(vld1_u8(a + x), vld1_u8(b + x)), cd = vzip_u8(vld1_u8(c + x), vld1_u8(d + x));
            const uint32x2x2_t left = vzip_u32(vreinterpret_u32_u8(ab.val[0]), vreinterpret_u32_u8(cd.val[0]));
            const uint32x2x2_t right = vzip_u32(vreinterpret_u32_u8(ab.val[1]), vreinterpret_u32_u8(cd.val[1]));
            vst1q_u8(out + row + column, vreinterpretq_u8_u32(vcombine_u32(left.val[0], left.val[1])));
            column = (column - xs) & xs;
            vst1q_u8(out + row + column, vreinterpretq_u8_u32(vcombine_u32(right.val[0], right.val[1])));
            column = (column - xs) & xs;
        }
#else
        for (std::uint32_t x = 0u; x < width; x += 4u, column = (column - xs) & xs)
            for (std::uint32_t k = 0u; k < 4u; ++k)
            {
                std::uint8_t *const to = out + row + column + (k & 1u) * 2u + (k >> 1u) * 8u;
                to[0] = a[x + k];
                to[1] = b[x + k];
                to[4] = c[x + k];
                to[5] = d[x + k];
            }
#endif
    }
}

inline void swizzle32(const std::uint32_t *in, std::uint32_t width, std::uint32_t height, std::vector<std::uint32_t> &out)
{
    // where the bits of x go; those of y are the others. The longer side has its last bits on their own at the top.
    std::uint32_t xMask = 0u, yMask = 0u, bit = 1u;
    for (std::uint32_t w = width, h = height; w > 1u || h > 1u;)
    {
        if (h > 1u)
        {
            yMask |= bit;
            bit <<= 1u;
            h >>= 1u;
        }
        if (w > 1u)
        {
            xMask |= bit;
            bit <<= 1u;
            w >>= 1u;
        }
    }
    out.resize(static_cast<std::size_t>(width) * height);
    // Squares of 4 x 4 (both sides are at least 8): 64 bytes in a row, y first. Pixel by pixel this took 4 ms for 256 x 256.
    const std::uint32_t xs = xMask & ~15u, ys = yMask & ~15u;
    std::uint32_t row = 0u;
    for (std::uint32_t y = 0u; y < height; y += 4u, row = (row - ys) & ys) // the next number with these bits
    {
        const std::uint32_t *a = in + static_cast<std::size_t>(y) * width, *b = a + width, *c = b + width, *d = c + width;
        std::uint32_t column = 0u;
        for (std::uint32_t x = 0u; x < width; x += 4u, column = (column - xs) & xs)
        {
            std::uint32_t *const to = out.data() + row + column;
#if defined(__ARM_NEON)
            const uint32x4x2_t ab = vzipq_u32(vld1q_u32(a + x), vld1q_u32(b + x)), cd = vzipq_u32(vld1q_u32(c + x), vld1q_u32(d + x));
            vst1q_u32(to, ab.val[0]);
            vst1q_u32(to + 4, cd.val[0]);
            vst1q_u32(to + 8, ab.val[1]);
            vst1q_u32(to + 12, cd.val[1]);
#else
            for (std::uint32_t k = 0u; k < 4u; ++k)
            {
                const std::uint32_t at = (k & 1u) * 2u + (k >> 1u) * 8u;
                to[at] = a[x + k];
                to[at + 1u] = b[x + k];
                to[at + 4u] = c[x + k];
                to[at + 5u] = d[x + k];
            }
#endif
        }
    }
}
}
