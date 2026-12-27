// Host test: recompiled SkyRasterUnlock_8to32 (0x4DDAA0) and SkyRasterUnlock_4to16 (0x4DDD30) against native versions.
// Build from outputs/p3fes-recompiled with RECOMP set to build-local/recomp-10e9d2fc09bb7152:
//   g++ -std=gnu++20 -O2 -msse4.1 -w -DPS2X_ENABLE_IOP_RPC_TRACE=0 -DPS2X_HAS_FFMPEG=0 -I ps2xRuntime/include -I $RECOMP \
//     -I ps2xRuntime/src/lib -I ps2xRuntime/src/lib/Kernel -I ps2xIOP/include \
//     -include $RECOMP/SkyRasterUnlock_8to32_0x4ddaa0.cpp -include $RECOMP/SkyRasterUnlock_4to16_0x4ddd30.cpp \
//     ps2xRuntime/src/lib/game_overrides/tests/p3fes_native_unswizzle_test.cpp -o unswizzle_test
// Only the unswizzler source is included; the runtime object is never touched, so it is storage without a constructor.
#include "../p3fes_native_unswizzle.cpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numeric>
#include <random>
#include <vector>

// The runtime's paths for addresses outside plain RAM. The test must not reach them.
#define SLOW(BITS, TYPE) \
    TYPE ps2SlowLoad##BITS(uint8_t *, R5900Context *, PS2Runtime *, uint32_t) { std::abort(); } \
    void ps2SlowStore##BITS(uint8_t *, R5900Context *, PS2Runtime *, uint32_t, TYPE) { std::abort(); }
SLOW(8, uint8_t)
SLOW(16, uint16_t)
SLOW(32, uint32_t)
SLOW(64, uint64_t)
SLOW(128, __m128i)
bool PS2Runtime::eeCheckpointSlow(uint32_t) noexcept { return false; }
bool PS2Runtime::replaceFunction(uint32_t, RecompiledFunction) { std::abort(); }
PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t) { std::abort(); }

namespace
{
    constexpr uint32_t kGuest8 = 0x4DDAA0u;
    constexpr uint32_t kGuest4 = 0x4DDD30u;
    constexpr uint32_t kFrame8 = 0x1090u;
    constexpr uint32_t kFrame4 = 0x0890u;
    constexpr uint32_t kReturnPc = 0x00123450u;

    using Fn = bool (*)(uint8_t *, R5900Context *, PS2Runtime *);
    using GuestFn = void (*)(uint8_t *, R5900Context *, PS2Runtime *);

    void put32(uint8_t *ram, uint32_t addr, uint32_t val)
    {
        std::memcpy(ram + addr, &val, sizeof(val));
    }

    void fillRandom(uint8_t *ptr, size_t len, std::mt19937 &rng)
    {
        size_t i = 0u;
        for (; i + 4u <= len; i += 4u)
        {
            const uint32_t v = rng();
            std::memcpy(ptr + i, &v, 4u);
        }
        for (; i < len; ++i)
            ptr[i] = static_cast<uint8_t>(rng());
    }

    bool regsMatch(const R5900Context &a, const R5900Context &b)
    {
        // v0 ($2), callee-saved ($16..$23), gp ($28), sp ($29), fp ($30), and ra ($31) must match full 128-bit state.
        constexpr int kChecked[] = {2, 16, 17, 18, 19, 20, 21, 22, 23, 28, 29, 30, 31};
        for (int reg : kChecked)
        {
            if (std::memcmp(&a.r[reg], &b.r[reg], sizeof(a.r[reg])) != 0)
                return false;
        }
        return true;
    }

    uint64_t touchedSize(bool is4bit, uint32_t width, uint32_t height, uint32_t stride)
    {
        const uint32_t rowChunk = is4bit ? (((width >> 1) + 15u) & ~15u) : ((width + 15u) & ~15u);
        const uint64_t yLast = static_cast<uint64_t>((height - 1u) & ~3u);
        const uint64_t readEnd = (yLast + 3u) * stride + rowChunk;
        const uint64_t writeEnd = (yLast + 2u) * stride + static_cast<uint64_t>(rowChunk) * 2u;
        return std::max(readEnd, writeEnd);
    }

    bool runRandomCase(std::mt19937 &rng, PS2Runtime *runtime, std::vector<uint8_t> &baseRam,
                       std::vector<uint8_t> &guestRam, std::vector<uint8_t> &nativeRam, bool is4bit,
                       uint32_t width, uint32_t height, uint32_t strideMode, uint32_t round)
    {
        const uint32_t frameBytes = is4bit ? kFrame4 : kFrame8;
        const uint32_t entry = is4bit ? kGuest4 : kGuest8;
        const GuestFn guestFn = is4bit ? &SkyRasterUnlock_4to16_0x4ddd30 : &SkyRasterUnlock_8to32_0x4ddaa0;
        const Fn nativeFn = is4bit ? &p3fes_native_unswizzle::unlock4to16 : &p3fes_native_unswizzle::unlock8to32;

        const uint32_t rowChunk = is4bit ? (((width >> 1) + 15u) & ~15u) : ((width + 15u) & ~15u);
        uint32_t stride = rowChunk;
        if (strideMode == 1u)
            stride = rowChunk + 16u;
        else if (strideMode == 2u)
            stride = rowChunk * 2u;
        else if (strideMode == 3u)
            stride = rowChunk * 2u + 16u * (1u + (rng() % 4u));

        const uint64_t touched = touchedSize(is4bit, width, height, stride);
        // Place raster, pixels, and stack in separate random 16-byte-aligned RAM slots.
        const uint32_t raster = 0x100000u + ((rng() % 0x1000u) << 4);
        const uint32_t sp = 0x180000u + frameBytes + ((rng() % 0x1000u) << 4);
        const uint32_t pixels = 0x200000u + ((rng() % 0x1000u) << 4);
        if (touched > PS2_RAM_SIZE - pixels)
        {
            std::printf("INTERNAL ERROR round %u touched=%llu exceeds RAM\n", round,
                        static_cast<unsigned long long>(touched));
            return false;
        }

        std::memcpy(guestRam.data(), baseRam.data(), PS2_RAM_SIZE);
        fillRandom(guestRam.data() + pixels, static_cast<size_t>(touched), rng);
        put32(guestRam.data(), raster + 0x04u, pixels);
        put32(guestRam.data(), raster + 0x0Cu, width);
        put32(guestRam.data(), raster + 0x10u, height);
        put32(guestRam.data(), raster + 0x18u, stride);
        std::memcpy(nativeRam.data(), guestRam.data(), PS2_RAM_SIZE);

        R5900Context start{};
        for (int reg = 1; reg < 32; ++reg)
            SET_GPR_U32(&start, reg, rng());
        SET_GPR_U32(&start, 4, raster);
        SET_GPR_U32(&start, 29, sp);
        SET_GPR_U32(&start, 31, kReturnPc);
        start.pc = entry;

        R5900Context a = start, b = start;
        guestFn(guestRam.data(), &a, runtime);
        while (a.pc != kReturnPc)
            guestFn(guestRam.data(), &a, runtime);

        const bool ok = nativeFn(nativeRam.data(), &b, runtime);
        if (!ok || b.pc != kReturnPc || a.pc != b.pc || !regsMatch(start, b) || !regsMatch(a, b))
        {
            std::printf("STATE MISMATCH %s round %u w=%u h=%u stride=%u ok=%d pc=%08X/%08X\n",
                        is4bit ? "4to16" : "8to32", round, width, height, stride, ok ? 1 : 0, a.pc, b.pc);
            return false;
        }

        // Only the guest's dead stack frame [sp - frameBytes, sp) may differ; compare all remaining bytes of RAM.
        std::memcpy(nativeRam.data() + (sp - frameBytes), guestRam.data() + (sp - frameBytes), frameBytes);
        if (std::memcmp(nativeRam.data(), guestRam.data(), PS2_RAM_SIZE) != 0)
        {
            uint32_t at = 0u;
            while (at < PS2_RAM_SIZE && nativeRam[at] == guestRam[at])
                ++at;
            std::printf("RAM MISMATCH %s round %u w=%u h=%u stride=%u pixels=%08X at=%08X\n",
                        is4bit ? "4to16" : "8to32", round, width, height, stride, pixels, at);
            return false;
        }
        return true;
    }

    bool checkFallback(std::vector<uint8_t> &ram, std::vector<uint8_t> &snapshot, PS2Runtime *runtime, bool is4bit,
                       uint32_t raster, uint32_t sp, uint32_t pixels, int32_t width, int32_t height, int32_t stride,
                       bool nullRam, bool nullCtx, const char *name)
    {
        const Fn nativeFn = is4bit ? &p3fes_native_unswizzle::unlock4to16 : &p3fes_native_unswizzle::unlock8to32;
        const uint32_t entry = is4bit ? kGuest4 : kGuest8;
        if (raster != 0u && raster <= PS2_RAM_SIZE - 0x1Cu && (raster & 3u) == 0u)
        {
            put32(ram.data(), raster + 0x04u, pixels);
            put32(ram.data(), raster + 0x0Cu, static_cast<uint32_t>(width));
            put32(ram.data(), raster + 0x10u, static_cast<uint32_t>(height));
            put32(ram.data(), raster + 0x18u, static_cast<uint32_t>(stride));
        }
        snapshot = ram;
        R5900Context ctx{};
        SET_GPR_U32(&ctx, 2, 0xCAFEBABEu);
        SET_GPR_U32(&ctx, 4, raster);
        SET_GPR_U32(&ctx, 29, sp);
        SET_GPR_U32(&ctx, 31, kReturnPc);
        ctx.pc = entry;
        const R5900Context ctxBefore = ctx;

        const bool ok = nativeFn(nullRam ? nullptr : ram.data(), nullCtx ? nullptr : &ctx, runtime);
        if (ok || std::memcmp(ram.data(), snapshot.data(), PS2_RAM_SIZE) != 0 ||
            std::memcmp(&ctx, &ctxBefore, sizeof(ctx)) != 0)
        {
            std::printf("FALLBACK MISMATCH %s %s ok=%d\n", is4bit ? "4to16" : "8to32", name, ok ? 1 : 0);
            return false;
        }
        return true;
    }

    bool runFallbacks(std::vector<uint8_t> &ram, std::vector<uint8_t> &snapshot, PS2Runtime *runtime, bool is4bit)
    {
        const uint32_t frameBytes = is4bit ? kFrame4 : kFrame8;
        const uint32_t raster = 0x100000u;
        const uint32_t sp = 0x200000u;
        const uint32_t pixels = 0x300000u;
        const int32_t okW = 32, okH = 8, okS = is4bit ? 16 : 32;
        const int32_t maxW = 1024;

        bool pass = true;
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, pixels, okW, okH, okS, true, false, "nullRam");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, pixels, okW, okH, okS, false, true, "nullCtx");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, 0u, sp, pixels, okW, okH, okS, false, false, "raster0");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster + 2u, sp, pixels, okW, okH, okS, false, false, "rasterUnaligned");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, PS2_RAM_SIZE - 0x18u, sp, pixels, okW, okH, okS, false, false, "rasterOob");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, frameBytes - 16u, pixels, okW, okH, okS, false, false, "spLow");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, PS2_RAM_SIZE + 16u, pixels, okW, okH, okS, false, false, "spHigh");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp + 8u, pixels, okW, okH, okS, false, false, "spUnaligned");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, 0u, okW, okH, okS, false, false, "pixels0");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, pixels + 8u, okW, okH, okS, false, false, "pixelsUnaligned");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, PS2_RAM_SIZE, okW, okH, okS, false, false, "pixelsOob");
        // height=1 still accesses 4 rows (read y+3, write y+2). Verify the end-of-RAM check accounts for it.
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, PS2_RAM_SIZE - static_cast<uint32_t>(okS) * 3u,
                              okW, 1, okS, false, false, "pixelsTailOob");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, pixels, 0, okH, okS, false, false, "width0");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, pixels, -16, okH, okS, false, false, "widthNeg");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, pixels, maxW + (is4bit ? 2 : 1), okH, okS, false, false, "widthOverMax");
        if (is4bit)
        {
            pass &= checkFallback(ram, snapshot, runtime, true, raster, sp, pixels, 1, okH, 16, false, false, "widthOdd1");
            pass &= checkFallback(ram, snapshot, runtime, true, raster, sp, pixels, 33, okH, 16, false, false, "widthOdd33");
            pass &= checkFallback(ram, snapshot, runtime, true, raster, sp, pixels, 255, okH, 128, false, false, "widthOdd255");
        }
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, pixels, okW, 0, okS, false, false, "height0");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, pixels, okW, -4, okS, false, false, "heightNeg");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, pixels, okW, okH, 0, false, false, "stride0");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, pixels, okW, okH, -16, false, false, "strideNeg");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, pixels, 64, okH, 16, false, false, "strideTooSmall");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, pixels, okW, okH, okS + 8, false, false, "strideUnaligned");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, raster - 0x10u, okW, okH, okS, false, false, "overlapRaster");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, sp - frameBytes, okW, okH, okS, false, false, "overlapStack");
        pass &= checkFallback(ram, snapshot, runtime, is4bit, sp - 0x10u, sp, pixels, okW, okH, okS, false, false, "rasterOverlapStack");
        // Overflow check: 32-bit (yLast + 2) * stride wraps to 0x200 without 64-bit arithmetic.
        pass &= checkFallback(ram, snapshot, runtime, is4bit, raster, sp, pixels, okW, 0x01000001, 0x100, false, false, "mulOverflow");
        return pass;
    }
}

int main()
{
    std::mt19937 rng(0x50334645u);
    std::vector<uint8_t> baseRam(PS2_RAM_SIZE + 64u), guestRam(PS2_RAM_SIZE + 64u), nativeRam(PS2_RAM_SIZE + 64u);
    fillRandom(baseRam.data(), PS2_RAM_SIZE, rng);
    alignas(PS2Runtime) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime *runtime = reinterpret_cast<PS2Runtime *>(storage);

    std::vector<uint32_t> heights(256u);
    std::iota(heights.begin(), heights.end(), 1u);
    std::shuffle(heights.begin(), heights.end(), rng);

    uint32_t rounds = 0u;
    // 8to32: cover every width 1..256 and every height 1..256, plus edge/large cases up to 1024.
    for (uint32_t i = 0u; i < 256u; ++i)
    {
        if (!runRandomCase(rng, runtime, baseRam, guestRam, nativeRam, false, i + 1u, heights[i], rng() % 4u, rounds++))
            return 1;
    }
    constexpr uint32_t kEdgeW8[] = {1u, 15u, 16u, 17u, 31u, 32u, 255u, 256u, 512u, 1024u};
    constexpr uint32_t kEdgeH[] = {1u, 2u, 3u, 4u, 5u, 7u, 8u, 9u, 255u, 256u};
    for (uint32_t i = 0u; i < 44u; ++i)
    {
        const uint32_t w = i < 10u ? kEdgeW8[i] : (1u + (rng() % 256u));
        const uint32_t h = i < 10u ? kEdgeH[i] : (1u + (rng() % 256u));
        if (!runRandomCase(rng, runtime, baseRam, guestRam, nativeRam, false, w, h, i % 4u, rounds++))
            return 1;
    }

    // 4to16: cover every even width 2..256 (twice) and every height 1..256, plus edge/large cases up to 1024.
    std::shuffle(heights.begin(), heights.end(), rng);
    for (uint32_t i = 0u; i < 256u; ++i)
    {
        const uint32_t w = 2u * ((i % 128u) + 1u);
        if (!runRandomCase(rng, runtime, baseRam, guestRam, nativeRam, true, w, heights[i], rng() % 4u, rounds++))
            return 1;
    }
    constexpr uint32_t kEdgeW4[] = {2u, 4u, 30u, 32u, 34u, 62u, 64u, 256u, 512u, 1024u};
    for (uint32_t i = 0u; i < 44u; ++i)
    {
        const uint32_t w = i < 10u ? kEdgeW4[i] : 2u * (1u + (rng() % 128u));
        const uint32_t h = i < 10u ? kEdgeH[i] : (1u + (rng() % 256u));
        if (!runRandomCase(rng, runtime, baseRam, guestRam, nativeRam, true, w, h, i % 4u, rounds++))
            return 1;
    }

    if (!runFallbacks(nativeRam, guestRam, runtime, false) || !runFallbacks(nativeRam, guestRam, runtime, true))
        return 1;

    std::printf("PASS rounds=%u (300 8to32, 300 4to16) + fallbacks\n", rounds);
    return 0;
}
