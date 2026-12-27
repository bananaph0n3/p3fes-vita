#include "p3fes_native_unswizzle.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_memory.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace p3fes_native_unswizzle
{
    namespace
    {
        static_assert(std::endian::native == std::endian::little, "little-endian layout required");

        constexpr uint32_t kRasterFieldsBytes = 0x1Cu; // covers +0x04..+0x1B (pixels, width, height, stride)
        constexpr uint32_t kFrameBytes8 = 0x1090u;
        constexpr uint32_t kFrameBytes4 = 0x0890u;
        constexpr uint32_t kMaxRowBytes8 = 0x400u;
        constexpr uint32_t kMaxRowBytes4 = 0x200u;
        constexpr int32_t kMaxWidth = 1024;

        struct Call
        {
            uint32_t pixels = 0u;
            uint32_t width = 0u;
            uint32_t height = 0u;
            uint32_t stride = 0u;
            uint32_t rowChunk = 0u;
        };

        inline uint32_t load32(const uint8_t *ptr)
        {
            uint32_t value;
            std::memcpy(&value, ptr, sizeof(value));
            return value;
        }

        inline void store32(uint8_t *ptr, uint32_t value)
        {
            std::memcpy(ptr, &value, sizeof(value));
        }

        inline bool inRam(uint32_t addr, uint32_t size)
        {
            return addr != 0u && addr < PS2_RAM_SIZE && size <= PS2_RAM_SIZE - addr;
        }

        inline bool overlaps(uint64_t a, uint64_t aLen, uint64_t b, uint64_t bLen)
        {
            return a < b + bLen && b < a + aLen;
        }

        bool readAndValidate(const uint8_t *rdram, const R5900Context *ctx, uint32_t frameBytes, uint32_t maxRowBytes,
                             bool requireEvenWidth, Call &out)
        {
            if (!rdram || !ctx)
                return false;
            const uint32_t raster = getRegU32(ctx, 4);
            const uint32_t sp = getRegU32(ctx, 29);
            // Require 16-byte stack alignment so the guest's masked lq/sq frame stays within [sp - frameBytes, sp).
            if ((raster & 3u) != 0u || !inRam(raster, kRasterFieldsBytes))
                return false;
            if (sp < frameBytes || sp > PS2_RAM_SIZE || (sp & 15u) != 0u)
                return false;
            const uint32_t frameStart = sp - frameBytes;
            if (overlaps(raster, kRasterFieldsBytes, frameStart, frameBytes))
                return false;

            const uint32_t pixels = load32(rdram + raster + 0x04u);
            const int32_t width = static_cast<int32_t>(load32(rdram + raster + 0x0Cu));
            const int32_t height = static_cast<int32_t>(load32(rdram + raster + 0x10u));
            const int32_t stride = static_cast<int32_t>(load32(rdram + raster + 0x18u));
            if (width <= 0 || width > kMaxWidth || height <= 0 || stride <= 0)
                return false;
            if (requireEvenWidth && (width & 1) != 0)
                return false;
            // lq/sq ignore the low 4 address bits on PS2; require 16-byte alignment for exact byte equivalence.
            if ((pixels & 15u) != 0u || (stride & 15) != 0)
                return false;

            const uint32_t uWidth = static_cast<uint32_t>(width);
            const uint32_t uHeight = static_cast<uint32_t>(height);
            const uint32_t uStride = static_cast<uint32_t>(stride);
            const uint32_t rowChunk = requireEvenWidth ? (((uWidth >> 1) + 15u) & ~15u) : ((uWidth + 15u) & ~15u);
            if (rowChunk > maxRowBytes || uStride < rowChunk)
                return false;

            // Each y += 4 band always reads 4 rows [y..y+3] and writes 2 * rowChunk bytes to rows y and y+2.
            const uint64_t yLast = static_cast<uint64_t>((uHeight - 1u) & ~3u);
            const uint64_t readEnd = (yLast + 3u) * uStride + rowChunk;
            const uint64_t writeEnd = (yLast + 2u) * uStride + static_cast<uint64_t>(rowChunk) * 2u;
            const uint64_t touched = std::max(readEnd, writeEnd);
            if (pixels == 0u || pixels >= PS2_RAM_SIZE || touched > PS2_RAM_SIZE - pixels)
                return false;
            // The guest reloads RwRaster fields inside the loop and uses its stack frame as staging RAM.
            if (overlaps(pixels, touched, raster, kRasterFieldsBytes) || overlaps(pixels, touched, frameStart, frameBytes))
                return false;

            out = {pixels, uWidth, uHeight, uStride, rowChunk};
            return true;
        }

        inline void write8to32Block16(uint8_t *dst, const uint8_t *evenRow, const uint8_t *oddRow, uint32_t evenOff)
        {
            // Source bit map: row = {b0, b5}, col = {b1, b4^b0^parity, b3, b2}. Grouping by (b1, b0) turns each
            // 4-byte output word into a 4x4 byte transpose of two contiguous uint32_t loads from each row.
            const uint32_t oddOff = evenOff ^ 4u;
            const uint32_t u0 = load32(evenRow + evenOff);
            const uint32_t u1 = load32(oddRow + oddOff);
            const uint32_t u2 = load32(evenRow + evenOff + 8u);
            const uint32_t u3 = load32(oddRow + oddOff + 8u);
            for (uint32_t k = 0u; k < 4u; ++k)
            {
                const uint32_t shift = k * 8u;
                const uint32_t word = ((u0 >> shift) & 0xFFu) | (((u1 >> shift) & 0xFFu) << 8) |
                                      (((u2 >> shift) & 0xFFu) << 16) | (((u3 >> shift) & 0xFFu) << 24);
                store32(dst + k * 4u, word);
            }
        }

        inline uint32_t pack4to16Quad(uint8_t e0, uint8_t o0, uint8_t e1, uint8_t o1)
        {
            const uint32_t b0 = (e0 & 0x0Fu) | ((o0 & 0x0Fu) << 4);
            const uint32_t b1 = (e1 & 0x0Fu) | ((o1 & 0x0Fu) << 4);
            const uint32_t b2 = (e0 >> 4) | (o0 & 0xF0u);
            const uint32_t b3 = (e1 >> 4) | (o1 & 0xF0u);
            return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24);
        }

        inline void write4to16Block16(uint8_t *dst, const uint8_t *evenRow, const uint8_t *oddRow, uint32_t parityOff)
        {
            // Source bit map: row = {b0, b6}, srcByte = {b5, b1, b4^b0^parity, b3}, srcNib = b2.
            // Output low/high nibbles (b0=0/1) share srcNib and differ by row += 2 and srcByte ^= 2.
            const uint32_t e0 = parityOff;
            const uint32_t o0 = e0 ^ 2u;
            store32(dst + 0u, pack4to16Quad(evenRow[e0 + 0u], oddRow[o0 + 0u], evenRow[e0 + 4u], oddRow[o0 + 4u]));
            store32(dst + 4u, pack4to16Quad(evenRow[e0 + 1u], oddRow[o0 + 1u], evenRow[e0 + 5u], oddRow[o0 + 5u]));
            store32(dst + 8u, pack4to16Quad(evenRow[o0 + 0u], oddRow[e0 + 0u], evenRow[o0 + 4u], oddRow[e0 + 4u]));
            store32(dst + 12u, pack4to16Quad(evenRow[o0 + 1u], oddRow[e0 + 1u], evenRow[o0 + 5u], oddRow[e0 + 5u]));
        }
    }

    bool unlock8to32(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)runtime;
        Call call;
        if (!readAndValidate(rdram, ctx, kFrameBytes8, kMaxRowBytes8, false, call))
            return false;

        // Output column 2 * t6 overtakes input column t6 inside the same row, so stage all 4 rows before writing.
        alignas(16) uint8_t stage[4u * kMaxRowBytes8];
        const uint8_t *r0 = stage;
        const uint8_t *r1 = stage + call.rowChunk;
        const uint8_t *r2 = stage + 2u * call.rowChunk;
        const uint8_t *r3 = stage + 3u * call.rowChunk;
        uint8_t *base = rdram + call.pixels;

        for (uint32_t y = 0u; y < call.height; y += 4u)
        {
            uint8_t *dst0 = base + static_cast<size_t>(y) * call.stride;
            for (uint32_t r = 0u; r < 4u; ++r)
                std::memcpy(stage + r * call.rowChunk, dst0 + static_cast<size_t>(r) * call.stride, call.rowChunk);

            uint8_t *dst2 = dst0 + static_cast<size_t>(2u) * call.stride;
            const uint32_t parityOff = (y & 4u) ? 4u : 0u;
            for (uint32_t t6 = 0u, t8 = 0u; t6 < call.width; t6 += 16u, t8 += 32u)
            {
                write8to32Block16(dst0 + t8, r0 + t6, r2 + t6, parityOff);
                write8to32Block16(dst0 + t8 + 16u, r0 + t6, r2 + t6, parityOff ^ 4u);
                write8to32Block16(dst2 + t8, r1 + t6, r3 + t6, parityOff);
                write8to32Block16(dst2 + t8 + 16u, r1 + t6, r3 + t6, parityOff ^ 4u);
            }
        }

        ctx->pc = getRegU32(ctx, 31);
        return true;
    }

    bool unlock4to16(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)runtime;
        Call call;
        if (!readAndValidate(rdram, ctx, kFrameBytes4, kMaxRowBytes4, true, call))
            return false;

        // Output column a3 advances at twice the staged byte rate a3 >> 1, so stage all 4 rows before writing.
        alignas(16) uint8_t stage[4u * kMaxRowBytes4];
        const uint8_t *r0 = stage;
        const uint8_t *r1 = stage + call.rowChunk;
        const uint8_t *r2 = stage + 2u * call.rowChunk;
        const uint8_t *r3 = stage + 3u * call.rowChunk;
        uint8_t *base = rdram + call.pixels;

        for (uint32_t y = 0u; y < call.height; y += 4u)
        {
            uint8_t *dst0 = base + static_cast<size_t>(y) * call.stride;
            for (uint32_t r = 0u; r < 4u; ++r)
                std::memcpy(stage + r * call.rowChunk, dst0 + static_cast<size_t>(r) * call.stride, call.rowChunk);

            uint8_t *dst2 = dst0 + static_cast<size_t>(2u) * call.stride;
            const uint32_t parityOff = (y & 4u) ? 2u : 0u;
            for (uint32_t a3 = 0u; a3 < call.width; a3 += 32u)
            {
                const uint32_t sx = a3 >> 1;
                write4to16Block16(dst0 + a3, r0 + sx, r2 + sx, parityOff);
                write4to16Block16(dst0 + a3 + 16u, r0 + sx + 8u, r2 + sx + 8u, parityOff);
                write4to16Block16(dst2 + a3, r1 + sx, r3 + sx, parityOff);
                write4to16Block16(dst2 + a3 + 16u, r1 + sx + 8u, r3 + sx + 8u, parityOff);
            }
        }

        ctx->pc = getRegU32(ctx, 31);
        return true;
    }
}
