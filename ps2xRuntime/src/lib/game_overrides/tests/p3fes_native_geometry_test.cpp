// Host test of p3fes_native_geometry.cpp against the generated code: RpGeometryUnlock (0x4933D0) and the effects' grid (0x323FB0),
// with their generated callees. Same memory, frames, saved registers, result and calls, with calls that have to wait.
#include "librpworld_bageomet_004933d0_0x4933d0.cpp"
#include "librpworld_bamatlst_00495b10_0x495b10.cpp"
#include "_rpMaterialListGetMaterial_0x495320.cpp"
#include "librpworld_bamatlst_00495cf0_0x495cf0.cpp"
#include "mdlEffect_00323fb0_0x323fb0.cpp"
#include "RpGeometryTriangleSetVertexIndices_0x493210.cpp"
#include "RpGeometryTriangleSetMaterial_0x493230.cpp"
#include "_rpMaterialListFindMaterialIndex_0x495480.cpp"
#include "librpworld_bamateri_00495340_0x495340.cpp"
#include "../p3fes_native_geometry.cpp"
#include "p3fes_guest_test.h"
using namespace p3fes_native_geometry;

constexpr uint32_t kGeometry = 0x600000u, kMaterials = 0x601000u, kTextures = 0x603000u, kList = 0x604000u, kObject = 0x605000u,
                   kAtomic = 0x605100u, kLayerMaterials = 0x605200u, kPattern = 0x605400u, kTriangles = 0x610000u, kArena = 0x700000u,
                   kArenaEnd = 0xA00000u;
uint32_t g_top = kArena, g_entrySp = 0u, g_frameSize = 0u, g_meshes = 0u;

uint32_t take(uint8_t *ram, uint32_t bytes)
{
    const uint32_t at = g_top;
    g_top += (bytes + 31u) & ~15u;
    std::memset(ram + at, 0xA5, bytes);
    return at;
}
void noteFrame(const uint8_t *ram) { noteMemory(ram, g_entrySp - g_frameSize, g_entrySp); }
void allocate(uint8_t *ram, R5900Context *c, PS2Runtime *) { note(c, 1u, 2, 0); noteFrame(ram); back(c, take(ram, getRegU32(c, 4))); }
void release(uint8_t *ram, R5900Context *c, PS2Runtime *) { note(c, 2u, 1, 0); noteFrame(ram); back(c, 0u); }
void reallocate(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    note(c, 3u, 3, 0);
    const uint32_t to = take(ram, getRegU32(c, 5));
    std::memcpy(ram + to, ram + getRegU32(c, 4), getRegU32(c, 5) - 0x50u);
    back(c, to);
}
void freeListTake(uint8_t *ram, R5900Context *c, PS2Runtime *) { note(c, 4u, 1, 0); noteFrame(ram); back(c, take(ram, 12u)); }
void freeListGive(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, 5u, 2, 0); back(c, 0u); }
void _rpMeshOptimise_0x499140(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    note(c, 6u, 2, 0);
    noteFrame(ram);
    noteMemory(ram, kArena, g_top);
    back(c, g_meshes);
}
#define STUB(name, id, words) void name(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, id, words, 0); back(c, 0u); }
STUB(librpworld_bamatlst_00495c20_0x495c20, 7u, 1)
STUB(librpworld_bamatlst_00495c80_0x495c80, 8u, 1)
STUB(librwcore_babinmtx_004c1d10_0x4c1d10, 9u, 2)
STUB(librwcore_babinmtx_004c1c50_0x4c1c50, 10u, 1)

// 0x323C20 makes the geometry: triangles and a material list with room for some of the materials
uint32_t g_listCount = 0u, g_listRoom = 0u;
void mdlEffect_00323c20_0x323c20(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    note(c, 11u, 4, 0);
    noteFrame(ram);
    set32(ram, kGeometry + 0x20u, take(ram, 4u * g_listRoom + 0x50u));
    set32(ram, kGeometry + 0x24u, g_listCount);
    set32(ram, kGeometry + 0x28u, g_listRoom);
    for (uint32_t i = 0; i < g_listCount; ++i)
        set32(ram, at32(ram, kGeometry + 0x20u) + 4u * i, kMaterials + 0x20u * i);
    back(c, kObject);
}

void p3fes_native_collision::forget(uint32_t) {}

int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    g_code = {{0x323FB0u, &mdlEffect_00323fb0_0x323fb0}, {0x493210u, &RpGeometryTriangleSetVertexIndices_0x493210},
              {0x493230u, &RpGeometryTriangleSetMaterial_0x493230}, {0x4933D0u, &librpworld_bageomet_004933d0_0x4933d0},
              {0x495320u, &_rpMaterialListGetMaterial_0x495320}, {0x495340u, &librpworld_bamateri_00495340_0x495340},
              {0x495480u, &_rpMaterialListFindMaterialIndex_0x495480}, {0x495B10u, &librpworld_bamatlst_00495b10_0x495b10},
              {0x495CF0u, &librpworld_bamatlst_00495cf0_0x495cf0}};
    for (const auto &[at, function] : g_code)
        slot(at) = function;
    slot(0x323C20) = &mdlEffect_00323c20_0x323c20;
    slot(0x300000) = &allocate; slot(0x300010) = &release; slot(0x300020) = &reallocate; slot(0x300030) = &freeListTake;
    slot(0x300040) = &freeListGive; slot(0x499140) = &_rpMeshOptimise_0x499140; slot(0x495C20) = &librpworld_bamatlst_00495c20_0x495c20; slot(0x495C80) = &librpworld_bamatlst_00495c80_0x495c80;
    slot(0x4C1D10) = &librwcore_babinmtx_004c1d10_0x4c1d10; slot(0x4C1C50) = &librwcore_babinmtx_004c1c50_0x4c1c50;
    g_unlock = &librpworld_bageomet_004933d0_0x4933d0;
    g_grid = &mdlEffect_00323fb0_0x323fb0;

    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    Dice dice(5);
    unsigned long long triangles = 0, fellBack = 0;
    const auto world = [&](uint8_t *ram) {
        set32(ram, 0x960178u, 0x300000u); set32(ram, 0x96017Cu, 0x300010u); set32(ram, 0x960180u, 0x300020u);
        set32(ram, 0x960188u, 0x300030u); set32(ram, 0x96018Cu, 0x300040u); set32(ram, kTestGp - 0x44A8u, 0x606000u);
        for (uint32_t i = 0; i < 64u; ++i)
        {
            const uint32_t m = kMaterials + 0x20u * i;
            set32(ram, m, dice.pick(4) ? kTextures + 0x20u * dice.pick(6) : 0u);
            set32(ram, m + 8u, dice.pick(3) * 0x1230u);
            set32(ram, m + 0x18u, dice.pick(100));
        }
        for (uint32_t i = 0; i < 6u; ++i)
            set32(ram, kTextures + 0x20u * i, dice.pick(5) ? 0x620000u + 0x40u * dice.pick(4) : 0u);
    };
    for (g_round = 0; g_round < 6000; ++g_round)
    {
        const bool grid = g_round % 2 == 1;
        uint8_t *ram = a.data();
        g_waits = g_round % 3 == 0;
        std::memset(ram + 0x600000u, 0, 0x100000u);
        for (uint32_t i = kStackTop - 0x2000u; i < kStackTop; i += 4u) set32(ram, i, dice.any());
        world(ram);
        g_top = kArena;
        R5900Context x, y;
        uint32_t entry;
        PS2Runtime::RecompiledFunction original, hook;
        if (!grid)
        {
            const uint32_t n = dice.pick(20) ? 8u + dice.pick(300) : dice.pick(9), materials = dice.pick(30) ? 1u + dice.pick(12) : 0u;
            set32(ram, kGeometry + 8u, dice.pick(16));
            set32(ram, kGeometry + 0x10u, n);
            set32(ram, kGeometry + 0x20u, kList);
            set32(ram, kGeometry + 0x24u, materials);
            set32(ram, kGeometry + 0x2Cu, kTriangles);
            set32(ram, kGeometry + 0x54u, dice.pick(20) ? 0u : 0x640000u);
            for (uint32_t i = 0; i < 64u; ++i) set32(ram, kList + 4u * i, kMaterials + 0x20u * dice.pick(64));
            const bool strays = dice.pick(12) == 0; // a triangle whose material is outside the list: the guest takes over there
            for (uint32_t i = 0; i < n; ++i)
                for (uint32_t k = 0; k < 4u; ++k)
                {
                    const uint16_t v = static_cast<uint16_t>(k < 3u ? dice.any() : (materials ? dice.pick(materials) : 0u));
                    std::memcpy(ram + kTriangles + 8u * i + 2u * k, &v, 2u);
                }
            if (strays && materials >= 8u && n > 4u)
            {
                const uint16_t v = static_cast<uint16_t>(materials);
                std::memcpy(ram + kTriangles + 8u * (n / 2u) + 6u, &v, 2u);
                set32(ram, kList + 4u * materials, kMaterials);
                for (uint32_t i = 0; i < materials; ++i) set32(ram, kMaterials + 0x20u * i, kTextures), set32(ram, kList + 4u * i, kMaterials + 0x20u * i);
                ++fellBack;
            }
            g_meshes = dice.pick(6) ? 0x650000u : 0u;
            entry = 0x4933D0u;
            x = dice.context(entry, {kGeometry});
            g_frameSize = 0xC0u;
            original = &librpworld_bageomet_004933d0_0x4933d0;
            hook = &unlockHook;
            triangles += n;
        }
        else
        {
            const uint32_t layers = dice.pick(5), columns = dice.pick(12), points = dice.pick(2) ? 3u : 4u;
            g_listRoom = dice.pick(3) ? 20u : 1u;
            g_listCount = dice.pick(2) ? 0u : dice.pick(g_listRoom + 1u > 4u ? 4u : g_listRoom + 1u);
            set32(ram, kObject + 0x10u, kAtomic);
            set32(ram, kAtomic + 0x18u, kGeometry);
            set32(ram, kObject + 0x28u, kLayerMaterials);
            set32(ram, kGeometry + 0x2Cu, kTriangles);
            for (uint32_t i = 0; i < 8u; ++i) set32(ram, kLayerMaterials + 4u * i, dice.pick(8) ? kMaterials + 0x20u * dice.pick(6) : 0u);
            for (uint32_t i = 0; i < 128u; i += 2u)
            {
                const uint16_t v = static_cast<uint16_t>(dice.pick(8));
                std::memcpy(ram + kPattern + i, &v, 2u);
            }
            entry = 0x323FB0u;
            x = dice.context(entry, {layers | (dice.pick(2) << 16), columns | (dice.pick(2) << 16), kPattern, points, 0x4Cu});
            SET_GPR_U32(&x, 8, 0x4Cu);
            g_frameSize = 0xF0u;
            original = &mdlEffect_00323fb0_0x323fb0;
            hook = &gridHook;
            triangles += layers * columns * 2u * (points - 1u);
        }
        g_entrySp = getRegU32(&x, 29);
        y = x;
        b = a;
        const uint32_t seed = g_count, listRoom = g_listRoom;
        runToEnd(ram, x, &runtime, original);
        const auto guest = g_log;
        const uint32_t top = g_top;
        g_count = seed; g_top = kArena; g_listRoom = listRoom;
        slot(entry) = hook;
        runToEnd(b.data(), y, &runtime, hook);
        slot(entry) = original;
        CHECK(sameLog(guest, g_log));
        CHECK(top == g_top);
        CHECK(sameSaved(x, y) && getRegU32(&x, 2) == getRegU32(&y, 2));
        CHECK(sameMemory(a, b, 0x600000u, 0x700000u, 0u) && sameMemory(a, b, kArena, kArenaEnd, 0u));
        CHECK(sameMemory(a, b, g_entrySp, kStackTop, 0u));
    }
    std::printf("PASS: 6000 calls the same (%llu triangles, %llu with a stray material, %u waits; native %llu+%llu, guest %llu+%llu)\n", triangles,
                fellBack, g_waited, g_unlocks.triangles, g_grids.triangles, g_unlocks.guest, g_grids.guest);
}
