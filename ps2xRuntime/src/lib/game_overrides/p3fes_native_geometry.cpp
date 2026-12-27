#include "p3fes_native_geometry.h"
#include "p3fes_native_collision.h"

#include "p3fes_guest_frame.h"

#include <cstdio>
#include <cstdlib>

// An attack effect makes a geometry of some thousand triangles when it starts, and both of the loops below walked it a triangle at a
// time through two or three guest functions, while the frame waited. They run natively here; the rest of each function stays the guest's.
// 0x4933D0  RpGeometryUnlock: hands every triangle to the mesh builder, with its material's number among the textures, rasters and
//           pipelines seen so far (495320 and 495CF0 inline). The guest goes on behind the loop, or at the triangle where the builder
//           would have to grow.
// 0x323FB0  the effects' grid of triangles: indices and material of each one (493210, 493230 and 495480 inline). A material that the
//           geometry does not know yet is entered by the guest's 493230.
namespace p3fes_native_geometry
{
namespace
{
using p3fes_guest::Guest;
using p3fes_guest::U;
using p3fes_guest::half;
using p3fes_guest::inRam;
using p3fes_guest::put;
using p3fes_guest::putHalf;
using p3fes_guest::word;
using Fn = PS2Runtime::RecompiledFunction;
constexpr U kUnlock = 0x4933D0u, kUnlockLoop = 0x4934A4u, kUnlockNext = 0x4935ECu, kGrid = 0x323FB0u, kGridTriangle = 0x324080u;
constexpr U kBuilderBegin = 0x495B10u, kAllocPointer = 0x960178u, kSetMaterial = 0x493230u, kGridCreate = 0x323C20u;
Fn g_unlock, g_grid;
struct Counts { unsigned long long calls = 0, triangles = 0, guest = 0; } g_unlocks, g_grids;

// Saves and restores a frame as the two functions keep it: $ra, then $s0.. and $fp with 16 bytes each
constexpr int kSaved[] = {16, 17, 18, 19, 20, 21, 22, 23, 30};

// $ra and ctx are set up as at `at`, the guest's own function goes on from there
void goOn(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime, Fn guest, U at)
{
    ctx->pc = at;
    guest(ram, ctx, runtime);
}

// The position of `value` in the list at `list`, `count` (16 bits, as the guest counts) long; entered at the end if it is new
U place(uint8_t *ram, U list, U &count, U value)
{
    for (U i = 0u; i < count; i = (i + 1u) & 0xFFFFu)
        if (word(ram, list + 4u * i) == value)
            return i;
    const U at = count;
    put(ram, list + 4u * at, value);
    count = (count + 1u) & 0xFFFFu;
    return at;
}

void unlockHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U geometry = getRegU32(ctx, 4), top = getRegU32(ctx, 29);
    const U sp = top - 0xC0u;
    if (ctx->pc == kUnlock)
        p3fes_native_collision::forget(geometry);
    if (ctx->pc != kUnlock || (top & 15u) != 0u || !inRam(sp, 0xC0u) || !inRam(geometry, 0x60u) || word(ram, geometry + 0x54u) != 0u)
        return g_unlock(ram, ctx, runtime);
    const U triangles = word(ram, geometry + 0x10u), materials = word(ram, geometry + 0x24u);
    // Small geometries, empty ones and anything unusual stay with the guest
    if (triangles - 8u > 0xFFF0u || materials - 1u >= 0x1000u || !inRam(word(ram, geometry + 0x2Cu), 8u * triangles) ||
        !inRam(word(ram, geometry + 0x20u), 4u * materials) || !inRam(word(ram, kAllocPointer), 4u))
        return g_unlock(ram, ctx, runtime);
    ++g_unlocks.calls;
    // what the guest saves
    std::memcpy(ram + sp + 0xA0u, &ctx->r[31], 8u);
    for (U i = 0u; i < 9u; ++i)
        std::memcpy(ram + sp + 0x10u + 0x10u * i, &ctx->r[kSaved[i]], 16u);
    SET_GPR_U32(ctx, 29, sp);
    SET_GPR_U64(ctx, 22, 0u);
    SET_GPR_U64(ctx, 21, GPR_U64(ctx, 4));
    SET_GPR_U64(ctx, 19, 0u);
    SET_GPR_U64(ctx, 18, 0u);
    Guest guest{ram, ctx, runtime};
    if (!guest.call(kBuilderBegin, 0x49341Cu, triangles))
        return;
    const U builder = getRegU32(ctx, 2);
    if (builder == 0u)
        return goOn(ram, ctx, runtime, g_unlock, 0x493424u);
    put(ram, sp + 0xB4u, builder);
    // three lists with a place per material
    const auto allocate = [&](U at, U bytes, U kind) {
        const U function = word(ram, kAllocPointer);
        SET_GPR_U32(ctx, 2, function);
        SET_GPR_U32(ctx, 4, bytes);
        SET_GPR_U32(ctx, 5, kind);
        SET_GPR_U32(ctx, 31, at + 8u);
        return runtime->dispatchGuestBranch(ram, ctx, function, at, at + 8u, PS2Runtime::GuestBranchKind::IndirectCall, "JALR");
    };
    const U bytes = word(ram, geometry + 0x24u) << 2;
    SET_GPR_U64(ctx, 1, 1u);
    SET_GPR_S32(ctx, 16, static_cast<int32_t>(bytes));
    SET_GPR_S32(ctx, 17, static_cast<int32_t>(kAllocPointer));
    if (!allocate(0x493454u, bytes, 0x10006u))
        return;
    SET_GPR_U64(ctx, 20, GPR_U64(ctx, 2));
    SET_GPR_S32(ctx, 3, 0x10000);
    if (!allocate(0x49346Cu, bytes, 0x10503u))
        return;
    put(ram, sp + 0xBCu, getRegU32(ctx, 2));
    if (!allocate(0x493484u, bytes, 0x10503u))
        return;
    put(ram, sp + 0xB8u, getRegU32(ctx, 2));
    SET_GPR_U64(ctx, 23, 0u);
    SET_GPR_U64(ctx, 30, 0u);
    SET_GPR_U64(ctx, 1, 1u);

    const U textures = getRegU32(ctx, 20), rasters = word(ram, sp + 0xBCu), pipelines = word(ram, sp + 0xB8u);
    const U n = word(ram, geometry + 0x10u), mats = word(ram, geometry + 0x24u), list = word(ram, geometry + 0x20u), tris = word(ram, geometry + 0x2Cu);
    U textureCount = 0u, rasterCount = 0u, pipelineCount = 0u, i = 0u, raster = 0u;
    if (mats - 1u < 0x1000u && inRam(textures, 4u * mats) && inRam(rasters, 4u * mats) && inRam(pipelines, 4u * mats) && inRam(list, 4u * mats) &&
        n - 1u <= 0xFFFFu && inRam(tris, 8u * n) && inRam(builder, 12u))
        for (; i < n; ++i)
        {
            const U triangle = tris + 8u * i, number = half(ram, triangle + 6u);
            if (number >= mats)
                break;
            const U material = word(ram, list + 4u * number);
            if (!inRam(material, 12u))
                break;
            const U texture = word(ram, material);
            if (texture != 0u && !inRam(texture, 4u))
                break;
            const U count = word(ram, builder + 4u), entry = word(ram, builder + 8u) + 20u * count;
            if (count >= word(ram, builder) || !inRam(entry, 20u))
                break;
            const U textureAt = place(ram, textures, textureCount, texture);
            raster = texture ? word(ram, texture) : 0u;
            const U rasterAt = place(ram, rasters, rasterCount, raster);
            const U pipelineAt = place(ram, pipelines, pipelineCount, word(ram, material + 8u));
            const uint64_t kept = pipelineAt;
            std::memcpy(ram + sp, &kept, 8u);
            const U v0 = half(ram, triangle), v1 = half(ram, triangle + 2u), v2 = half(ram, triangle + 4u);
            put(ram, entry + 8u, material);
            putHalf(ram, entry, v0);
            putHalf(ram, entry + 2u, v1);
            putHalf(ram, entry + 4u, v2);
            putHalf(ram, entry + 12u, number);
            putHalf(ram, entry + 14u, textureAt);
            putHalf(ram, entry + 16u, rasterAt);
            putHalf(ram, entry + 18u, pipelineAt);
            put(ram, builder + 4u, count + 1u);
        }
    g_unlocks.triangles += i;
    SET_GPR_U64(ctx, 18, static_cast<uint64_t>(rasterCount));
    SET_GPR_U64(ctx, 19, static_cast<uint64_t>(textureCount));
    SET_GPR_U64(ctx, 22, static_cast<uint64_t>(pipelineCount));
    if (i < n)
    {
        ++g_unlocks.guest;
        SET_GPR_S32(ctx, 23, static_cast<int32_t>(i));
        SET_GPR_S32(ctx, 30, static_cast<int32_t>(8u * i));
        return goOn(ram, ctx, runtime, g_unlock, kUnlockLoop);
    }
    SET_GPR_S32(ctx, 16, static_cast<int32_t>(raster));
    SET_GPR_S32(ctx, 17, static_cast<int32_t>(tris + 8u * (n - 1u)));
    SET_GPR_S32(ctx, 23, static_cast<int32_t>(n - 1u));
    SET_GPR_S32(ctx, 30, static_cast<int32_t>(8u * (n - 1u)));
    SET_GPR_U32(ctx, 31, kUnlockNext);
    goOn(ram, ctx, runtime, g_unlock, kUnlockNext);
}

// a0 how many grids, a1 the columns of each, a2 the indices of one column (into the 2 * a3 corners around it), a3 the points in a column,
// t0 the geometry's flags. Returns the effect object that 0x323C20 makes.
void gridHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U top = getRegU32(ctx, 29), pattern = getRegU32(ctx, 6), points = getRegU32(ctx, 7);
    const U sp = top - 0xF0u, across = points & 0xFFFFu;
    if (ctx->pc != kGrid || (top & 15u) != 0u || !inRam(sp, 0xF0u) || across - 2u > 14u || pattern % 2u != 0u || pattern < 0x1000u ||
        pattern > PS2_RAM_SIZE - 256u)
        return g_grid(ram, ctx, runtime);
    ++g_grids.calls;
    std::memcpy(ram + sp + 0x90u, &ctx->r[31], 8u);
    for (U i = 0u; i < 9u; ++i)
        std::memcpy(ram + sp + 0x10u * i, &ctx->r[kSaved[i]], 16u);
    const auto keep = [&](U offset, int reg) { std::memcpy(ram + sp + offset, &ctx->r[reg], 16u); };
    SET_GPR_U32(ctx, 29, sp);
    SET_GPR_U64(ctx, 18, GPR_U64(ctx, 4));
    put(ram, sp + 0xECu, pattern);
    SET_GPR_U64(ctx, 21, GPR_U64(ctx, 7));
    const U perColumn = 6u * (across - 1u), columns = getRegU32(ctx, 5) & 0xFFFFu, triangles = columns * 2u * (across - 1u);
    SET_GPR_S32(ctx, 3, static_cast<int32_t>(2u * (across - 1u)));
    SET_GPR_S32(ctx, 2, static_cast<int32_t>(perColumn));
    keep(0xD0u, 2);
    SET_GPR_U64(ctx, 23, static_cast<uint64_t>(columns));
    SET_GPR_U64(ctx, 5, static_cast<uint64_t>(((columns + 1u) * across) & 0xFFFFu));
    SET_GPR_S32(ctx, 2, static_cast<int32_t>(triangles));
    SET_GPR_U64(ctx, 6, static_cast<uint64_t>(triangles & 0xFFFFu));
    SET_GPR_U64(ctx, 7, GPR_U64(ctx, 8));
    SET_GPR_U32(ctx, 31, 0x324024u);
    if (!runtime->dispatchGuestBranch(ram, ctx, kGridCreate, 0x32401Cu, 0x324024u, PS2Runtime::GuestBranchKind::DirectCall, "JAL"))
        return;
    const U object = getRegU32(ctx, 2);
    if (!inRam(object, 0x2Cu) || !inRam(word(ram, object + 0x10u), 0x1Cu))
        return goOn(ram, ctx, runtime, g_grid, 0x324024u);
    const U geometry = word(ram, word(ram, object + 0x10u) + 0x18u);
    if (!inRam(geometry, 0x60u))
        return goOn(ram, ctx, runtime, g_grid, 0x324024u);
    put(ram, sp + 0xE8u, object);
    const U materials = word(ram, object + 0x28u);
    SET_GPR_S32(ctx, 3, static_cast<int32_t>(word(ram, object + 0x10u)));
    SET_GPR_S32(ctx, 20, static_cast<int32_t>(geometry));
    SET_GPR_S32(ctx, 2, static_cast<int32_t>(materials));
    keep(0xC0u, 2);
    SET_GPR_S32(ctx, 19, static_cast<int32_t>(word(ram, geometry + 0x2Cu)));
    SET_GPR_U64(ctx, 16, 0u);
    SET_GPR_U64(ctx, 17, 0u);
    const U grids = getRegU32(ctx, 18) & 0xFFFFu;
    SET_GPR_U64(ctx, 2, static_cast<uint64_t>(grids));
    keep(0xB0u, 2);
    SET_GPR_U64(ctx, 22, 0u);

    Guest guest{ram, ctx, runtime};
    U base = 0u, triangle = word(ram, geometry + 0x2Cu);
    for (U grid = 0u; grid < grids; ++grid)
    {
        const U slot = materials + 4u * grid;
        SET_GPR_S32(ctx, 17, static_cast<int32_t>(grid));
        std::memcpy(ram + sp + 0xA0u, ram + sp + 0xC0u, 16u);
        const uint64_t wide = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(slot)));
        std::memcpy(ram + sp + 0xA0u, &wide, 8u);
        for (U column = 0u; column < columns; ++column)
        {
            SET_GPR_U64(ctx, 30, static_cast<uint64_t>(base));
            for (U k = 0u; k < perColumn; k += 3u)
            {
                const auto registers = [&]() {
                    SET_GPR_U64(ctx, 16, static_cast<uint64_t>(base));
                    SET_GPR_S32(ctx, 17, static_cast<int32_t>(grid));
                    SET_GPR_S32(ctx, 18, static_cast<int32_t>(k));
                    SET_GPR_S32(ctx, 19, static_cast<int32_t>(triangle));
                    SET_GPR_S32(ctx, 22, static_cast<int32_t>(column));
                };
                if (!inRam(triangle, 8u) || !inRam(slot, 4u))
                {
                    ++g_grids.guest;
                    registers();
                    return goOn(ram, ctx, runtime, g_grid, kGridTriangle);
                }
                const U from = word(ram, sp + 0xECu) + 2u * k;
                const U a = (base + half(ram, from)) & 0xFFFFu, b = (base + half(ram, from + 2u)) & 0xFFFFu, c = (base + half(ram, from + 4u)) & 0xFFFFu;
                putHalf(ram, triangle, a);
                putHalf(ram, triangle + 2u, b);
                putHalf(ram, triangle + 4u, c);
                const U material = word(ram, slot);
                // 493230: the material's number in the geometry's list, looked for from the end
                U number = 0xFFFFu;
                if (material != 0u)
                {
                    const U list = word(ram, geometry + 0x20u);
                    int32_t j = static_cast<int32_t>(word(ram, geometry + 0x24u)) - 1;
                    if (static_cast<U>(j) >= 0x1000u || !inRam(list, 4u * (j + 1)))
                        j = -1;
                    while (j >= 0 && word(ram, list + 4u * j) != material)
                        --j;
                    if (j < 0)
                    {
                        // new to the geometry (or an odd list): the guest's own function, which may have to wait
                        registers();
                        if (!guest.call(kSetMaterial, 0x3240D0u, geometry, triangle, material))
                            return;
                        ++g_grids.triangles;
                        triangle += 8u;
                        continue;
                    }
                    number = static_cast<U>(j);
                }
                putHalf(ram, triangle + 6u, number);
                ++g_grids.triangles;
                triangle += 8u;
            }
            base = (base + getRegU32(ctx, 21)) & 0xFFFFu;
        }
        base = (base + getRegU32(ctx, 21)) & 0xFFFFu;
    }
    SET_GPR_S32(ctx, 2, static_cast<int32_t>(word(ram, sp + 0xE8u)));
    for (U i = 0u; i < 9u; ++i)
        std::memcpy(&ctx->r[kSaved[i]], ram + sp + 0x10u * i, 16u);
    uint64_t back;
    std::memcpy(&back, ram + sp + 0x90u, 8u);
    SET_GPR_U64(ctx, 31, back);
    SET_GPR_U32(ctx, 29, sp + 0xF0u);
    ctx->pc = static_cast<U>(back);
}
}

bool install(PS2Runtime &runtime)
{
    const char *option = std::getenv("P3FES_NATIVE_GEOMETRY");
    if (option && *option == '0')
        return false;
    const auto bind = [&](U address, Fn hook, Fn &original) {
        const Fn current = runtime.hasFunction(address) ? runtime.lookupFunction(address) : nullptr;
        if (!current || current == hook)
            return current != nullptr;
        original = current;
        return runtime.replaceFunction(address, hook);
    };
    const bool unlock = bind(kUnlock, &unlockHook, g_unlock);
    return bind(kGrid, &gridHook, g_grid) && unlock;
}

void logCounters()
{
    std::fprintf(stderr, "[p3fes-geometry] meshes=%llu triangles=%llu guest=%llu | grids=%llu triangles=%llu guest=%llu\n", g_unlocks.calls,
                 g_unlocks.triangles, g_unlocks.guest, g_grids.calls, g_grids.triangles, g_grids.guest);
}
}
