#include "p3fes_native_overlays.h"
#include "p3fes_im2d_depth.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_memory.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace p3fes_native_overlays
{
namespace
{
    constexpr uint32_t entry = 0x1D4610, gp = 0x7D2CF0, grid = 0x872240;
    constexpr uint32_t sky = 0x4D6B90, rp = 0x4D7F60;
    PS2Runtime::RecompiledFunction original;
    bool (*ready)();
    Submit submit;
    unsigned long long calls, batches, guest, interrupts;

    template<typename T = uint32_t>
    T read(const uint8_t *ram, uint32_t at)
    {
        T value;
        std::memcpy(&value, ram + at, sizeof(value));
        return value;
    }

    // K_FldFilter_InitQuads sets the 8 x 7 grid. Only the settled filter
    // has one colour table and no guest transition or interpolation writes.
    bool filter(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
    {
        if (ctx->pc != entry || getRegU32(ctx, 28) != gp || !ready() ||
            read(ram, 0x960090) != sky || read(ram, 0x9600A0) != 0x4EDBA0 ||
            read<float>(ram, gp - 0x4A48) != 1.0f) return false;
        const uint32_t id = read(ram, gp - 0x4A50), prev = read(ram, gp - 0x4A4C);
        const uint64_t table = read(ram, gp - 0x4A58) + uint64_t(id) * 292;
        const uint32_t sp = getRegU32(ctx, 29) - 0x1C0;
        const int bias = read<int32_t>(ram, gp - 0x4A54);
        const unsigned scale = read(ram, gp - 0x6A28);
        if (!id || table < 0x1000 || table + 292 > PS2_RAM_SIZE || (table & 3) ||
            (sp & 15) || sp < 0x1000 || sp > PS2_RAM_SIZE - 0x1C0 ||
            scale > 255 || bias < -255 || bias > 255) return false;
        const auto overlaps = [](uint32_t p, uint32_t n) {
            return (p < grid + 56 * 256 && p + n > grid) ||
                   (p < gp && p + n > gp - 0x7000) || (p < 0x9600A4 && p + n > 0x960090);
        };
        if (overlaps(sp, 0x1C0) || overlaps(table, 292) ||
            (sp + 0x1C0 > table && sp < table + 292)) return false;
        const unsigned mode = read(ram, table);
        if (mode > 3) return false;
        using p3fes::native_renderer::ScreenVertex;
        ScreenVertex vertices[224];
        for (unsigned i = 0; i < 224; ++i)
        {
            const unsigned p = grid + i * 64;
            auto &v = vertices[i];
            v.x = read<float>(ram, p);
            v.y = read<float>(ram, p + 4);
            v.z = read<float>(ram, p + 8);
            v.u = read<float>(ram, p + 16);
            v.v = read<float>(ram, p + 20);
            if (v.x != ((i / 4) % 8 + (i & 1)) * 80 || v.y != (i / 32 + ((i >> 1) & 1)) * 64 ||
                !std::isfinite(v.z) || !std::isfinite(v.u) || !std::isfinite(v.v)) return false;
        }

        // Mirror the frame before calling the real state setters. Their packet
        // writes, cache updates and scheduler return PCs stay on the usual path.
        std::memcpy(ram + sp, ctx->f + 20, 8);
        std::memcpy(ram + sp + 16, ctx->r + 16, 128);
        std::memcpy(ram + sp + 144, ctx->r + 30, 16);
        std::memcpy(ram + sp + 160, ctx->r + 31, 8);
        SET_GPR_U32(ctx, 29, sp);
        SET_GPR_U32(ctx, 16, 0x960090);
        SET_GPR_U32(ctx, 17, prev);
        SET_GPR_U32(ctx, 18, id);
        ctx->f[20] = 0;
        ctx->f[21] = ctx->f[0] = ctx->f[1] = ctx->f[2] = 1;
        ctx->fcr31 &= ~0x800000u;
        const auto state = [&](uint32_t target, uint32_t from, unsigned key, unsigned value) {
            SET_GPR_U32(ctx, 4, key);
            SET_GPR_U32(ctx, 5, value);
            SET_GPR_U32(ctx, 31, from + 8);
            if (target == sky) SET_GPR_U32(ctx, 2, sky);
            using Kind = PS2Runtime::GuestBranchKind;
            if (runtime->dispatchGuestBranch(ram, ctx, target, from, from + 8,
                    target == sky ? Kind::IndirectCall : Kind::DirectCall, target == sky ? "JALR" : "JAL"))
                return true;
            ++interrupts;
            return false;
        };
        if (!state(sky, 0x1D46C0, 6, 0) || !state(sky, 0x1D46D4, 8, 0) ||
            !state(sky, 0x1D46E8, 7, 2) || !state(sky, 0x1D46FC, 1, 0) ||
            !state(sky, 0x1D4710, 12, 1) || !state(rp, 0x1D4724, 3, 0x71801)) return true;
        const uint32_t offset = id * 292;
        std::memcpy(ram + sp + 0x1A0, &offset, 4);
        constexpr unsigned blend[] = {0x44, 0x48, 0x42, 6};
        constexpr unsigned pc[] = {0x1D4788, 0x1D479C, 0x1D47B0, 0x1D47C8};
        if (!state(rp, pc[mode], 2, blend[mode])) return true;
        // Resume after the last setter if the device failed to unbind the raster.
        if (read(ram, gp - 0x4F30) & 0x10)
        {
            ++guest;
            original(ram, ctx, runtime);
            return true;
        }
        const auto spill = [&](unsigned at, uint32_t value) {
            SET_GPR_U32(ctx, 2, value);
            std::memcpy(ram + sp + at, ctx->r + 2, 16);
        };
        spill(0x190, prev * 292);
        const float inv = p3fes_im2d::inverseDepthRange(read<uint64_t>(ram, gp - 17088));
        std::vector<ScreenVertex> triangles;
        triangles.reserve(336);
        for (unsigned q = 0; q < 56; ++q)
        {
            auto *quad = vertices + q * 4;
            for (unsigned j = 0; j < 4; ++j)
            {
                auto &v = quad[j];
                const unsigned corner = (q / 8 + j / 2) * 9 + q % 8 + j % 2;
                const auto *src = ram + table + 4 + corner * 4;
                v.z = p3fes_im2d::normalizedDepth(v.z, inv);
                for (unsigned k = 0; k < 4; ++k)
                {
                    int c = src[k];
                    if (k == 3)
                    {
                        c += bias;
                        // 1D48E0..1D4930 clamps only TL, TR and BR. BL wraps on SB.
                        if (j != 2) c = std::clamp(c, 0, 255);
                    }
                    const uint8_t byte = uint8_t(c * int(scale) / 255);
                    v.color[k] = byte;
                    const float channel = byte;
                    std::memcpy(ram + grid + (4 * q + j) * 64 + 32 + k * 4, &channel, 4);
                    if (q == 55) ram[sp + 0x1B0 + j * 4 + k] = byte;
                }
            }
            for (unsigned j : {0u, 1u, 2u, 2u, 1u, 3u}) triangles.push_back(quad[j]);
        }
        submit(ram, std::move(triangles));
        ++batches;
        // The Im2D hook clears the upper lanes of v0. Keep the last row's
        // stack spills, then run the original two restore calls and epilogue.
        ctx->r[2] = _mm_cvtsi32_si128(1);
        spill(0x180, offset + 216);
        // LQ v0,0x190(sp) at 1D4810 also reloads the original upper lanes.
        std::memcpy(ctx->r + 2, ram + sp + 0x190, 16);
        spill(0x170, prev * 292 + 216);
        spill(0x160, grid + 6 * 2048);
        ctx->r[2] = _mm_cvtsi32_si128(1);
        SET_GPR_U32(ctx, 16, 6);
        SET_GPR_U32(ctx, 17, 7);
        SET_GPR_U32(ctx, 31, 0x1D5034);
        ctx->pc = 0x1D5034;
        original(ram, ctx, runtime);
        return true;
    }

    void hook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
    {
        ++calls;
        if (filter(ram, ctx, runtime)) return;
        ++guest;
        original(ram, ctx, runtime);
    }
}

bool install(PS2Runtime &runtime, bool (*enabled)(), Submit draw)
{
    const char *opt = std::getenv("P3FES_NATIVE_OVERLAYS");
    if (opt && *opt == '0') return false;
    const auto fn = runtime.lookupFunction(entry);
    if (!fn || fn == hook) return fn != nullptr;
    original = fn;
    ready = enabled;
    submit = draw;
    return runtime.replaceFunction(entry, hook);
}

void logCounters()
{
    if (original) std::fprintf(stderr, "[p3fes-overlays] calls=%llu batches=%llu guest=%llu interrupted=%llu\n",
                               calls, batches, guest, interrupts);
}
}
