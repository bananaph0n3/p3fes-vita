// Host test of the step hook in p3fes_native_collision.cpp against the generated code (0x1ABD20): same stack, registers and calls.
#include "k_fldFrame_001abd20_0x1abd20.cpp"
#include "../p3fes_native_collision.cpp"
#include "p3fes_guest_test.h"
using namespace p3fes_native_collision;
uint32_t g_hits = 0u;
void MT_Scene_GetResListHead_0x3b5d50(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    const uint32_t heads = at32(ram, at32(ram, getRegU32(c, 28) - 0x57B0u) + 8u);
    back(c, heads ? at32(ram, heads + 4u * (getRegU32(c, 4) & 255u)) : 0u);
}
void memset_0x521408(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    std::memset(ram + getRegU32(c, 4), static_cast<int>(getRegU32(c, 5)), getRegU32(c, 6));
    back(c, getRegU32(c, 4));
}
// looks at the whole table and, now and then, enters a hit
void RpClumpForAllAtomics_0x4916d0(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    const uint32_t table = getRegU32(c, 6), sp = getRegU32(c, 29);
    note(c, 1u, 3, 0);
    noteMemory(ram, sp + 0xC0u, sp + 0xCC0u);
    for (uint32_t i = 0; i < g_hits; ++i)
    {
        const uint32_t n = at32(ram, sp + 0xBE4u);
        if (n >= 64u) break;
        for (uint32_t k = 0; k < 3u; ++k)
            setReal(ram, table + 12u * n + 4u * k, k == 1u ? 0.1f : 1.0f + i), setReal(ram, table + 0x300u + 12u * n + 4u * k, k == 0u ? 1.0f : 0.0f);
        setReal(ram, table + 0x600u + 4u * n, 0.25f + 0.1f * i);
        set32(ram, table + 0xA00u + 4u * n, 1u + i);
        set32(ram, sp + 0xBE4u, n + 1u);
        set32(ram, sp + 0xBE8u, n + 1u);
    }
    back(c, getRegU32(c, 4));
}
#define STUB(name, id, words) void name(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, id, words, 0); back(c, 0u); }
STUB(K_Scene_001a0250_0x1a0250, 2u, 0)
STUB(datUnit_002ff790_0x2ff790, 4u, 1)
STUB(k_fldFrame_001acb70_0x1acb70, 5u, 2)
STUB(k_fldFrame_001afd40_0x1afd40, 6u, 1)
STUB(k_fldFrame_001b0220_0x1b0220, 7u, 1)
STUB(y_misc_004353f0_0x4353f0, 8u, 1)
void RwV3dNormalize_0x4c69f0(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    const uint32_t to = getRegU32(c, 4), from = getRegU32(c, 5);
    for (uint32_t k = 0; k < 12u; k += 4u) set32(ram, to + k, at32(ram, from + k));
    note(c, 3u, 2, 0);
    back(c, 0u); c->f[0] = 1.0f;
}
void mdlGetClump_0x318b80(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, 9u, 1, 0); back(c, 0x700000u); }
void mdlGetMatrix_0x318b60(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, 10u, 1, 0); back(c, 0x710000u); }
int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    slot(0x3B5D50) = &MT_Scene_GetResListHead_0x3b5d50; slot(0x521408) = &memset_0x521408; slot(0x4916D0) = &RpClumpForAllAtomics_0x4916d0;
    slot(0x1A0250) = &K_Scene_001a0250_0x1a0250; slot(0x2FF790) = &datUnit_002ff790_0x2ff790; slot(0x1ACB70) = &k_fldFrame_001acb70_0x1acb70;
    slot(0x1AFD40) = &k_fldFrame_001afd40_0x1afd40; slot(0x1B0220) = &k_fldFrame_001b0220_0x1b0220; slot(0x4353F0) = &y_misc_004353f0_0x4353f0;
    slot(0x4C69F0) = &RwV3dNormalize_0x4c69f0; slot(0x318B80) = &mdlGetClump_0x318b80; slot(0x318B60) = &mdlGetMatrix_0x318b60;
    g_code = {{0x1ABD20u, &k_fldFrame_001abd20_0x1abd20}};
    g_step = &k_fldFrame_001abd20_0x1abd20;
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    Dice dice(11);
    constexpr uint32_t gp = kTestGp, world = 0x600000u, heads = 0x601000u, from = 0x602000u, way = 0x602010u, unit = 0x610000u;
    unsigned calls = 0u;
    for (g_round = 0; g_round < 3000; ++g_round)
    {
        uint8_t *ram = a.data();
        g_waits = g_round % 3 == 0; // the hook leaves waits to the guest behind the loop
        g_hits = dice.pick(4);
        for (uint32_t i = kStackTop - 0x4000u; i < kStackTop; i += 4u) set32(ram, i, dice.any());
        set32(ram, gp - 0x57B0u, world); set32(ram, world, dice.pick(90)); set32(ram, world + 8u, dice.pick(8) ? heads : 0u);
        setReal(ram, gp - 0x7DF4u, 3.4e38f);
        for (uint32_t i = 0; i < 22u; ++i) set32(ram, heads + 4u * i, 0u);
        for (uint32_t kind : {3u, 10u}) if (dice.pick(2))
        {
            const uint32_t u = unit + kind * 0x1000u; set32(ram, heads + 4u * kind, u);
            for (uint32_t i = 0; i < 0x200u; i += 4u) set32(ram, u + i, 0u);
            set32(ram, u, dice.pick(4) | 0x400u); set32(ram, u + 0x28u, dice.pick(4)); set32(ram, u + 0x110u, dice.pick(3)); set32(ram, u + 0x104u, 0x620000u);
        }
        for (uint32_t i = 0; i < 0x40u; i += 4u) setReal(ram, 0x710000u + i, static_cast<float>(dice.pick(500)));
        for (uint32_t i = 0; i < 12u; i += 4u) setReal(ram, from + i, dice.pick(4000) - 2000.0f), setReal(ram, way + i, dice.pick(9) - 4.0f);
        b = a;
        const uint32_t seed = g_count;
        R5900Context x = dice.context(0x1ABD20u, {dice.pick(9) ? 0x630000u : 0u, from, way, dice.pick(4) | 0x400u}), y;
        x.f[12] = 20.0f + dice.pick(40); y = x;
        const bool wait = g_waits; 
        runToEnd(ram, x, &runtime, &k_fldFrame_001abd20_0x1abd20);
        auto guest = g_log; calls += guest.size();
        g_waits = false; g_count = seed;
        runToEnd(b.data(), y, &runtime, &stepHook);
        g_waits = wait;
        CHECK(sameLog(guest, g_log));
        CHECK(sameSaved(x, y) && getRegU32(&x, 2) == getRegU32(&y, 2));
        CHECK(sameMemory(a, b, 0x600000u, 0x720000u, 0u) && sameMemory(a, b, kStackTop - 0x4000u, kStackTop, 0u));
    }
    std::printf("PASS: 3000 steps the same, %u words noted\n", calls);
}
