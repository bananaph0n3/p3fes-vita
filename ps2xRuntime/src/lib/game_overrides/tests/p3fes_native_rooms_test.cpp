// Host test against the generated code. Build as p3fes_native_frames_test.cpp says.
#include "../p3fes_native_rooms.cpp"
#include "k_fldrc_001b3e50_0x1b3e50.cpp"
#include "k_fldrc_001b4720_0x1b4720.cpp"
#include "K_Assert_0x19d3f0.cpp"
#include "K_Scene_GetFldAmbLightColor_0x19fd40.cpp"
#include "MT_Scene_GetResListHead_0x3b5d50.cpp"
#include "RpLightSetColor_0x4944b0.cpp"
#include "RpWorldAddCamera_0x49c160.cpp"
#include "RwMatrixTransform_0x4c3760.cpp"
#include "k_sceneDraw_0019fd70_0x19fd70.cpp"
#include "k_sceneDraw_0019fda0_0x19fda0.cpp"
#include "kwlnGetAmbientLight_0x198560.cpp"
#include "kwlnGetDirectionalLight_0x198570.cpp"
#include "kwlnGetWorld_0x198540.cpp"
#include "kwlnSetFlags_0x198610.cpp"
#include "kwln_00198580_0x198580.cpp"
#include "librpworld_baworobj_0049c1b0_0x49c1b0.cpp"
#include "librpworld_baworobj_0049c3d0_0x49c3d0.cpp"
#include "librpworld_baworobj_0049c480_0x49c480.cpp"
#include "librwcore_baframe_004cb270_0x4cb270.cpp"
#include "librwcore_baframe_004cb7f0_0x4cb7f0.cpp"
#include "resrcMngGetListHead_0x3b5430.cpp"
#include "p3fes_guest_test.h"

using namespace p3fes_native_rooms;

constexpr uint32_t kFrom = 0x500000u, kTo = 0x504000u, kSetter = 0x300000u;
bool g_nativeStates = true;
uint32_t g_beginAnswer = 1u, g_mischief = 0u;
// Every function around sees lights, worlds and camera as they are at that moment.
#define DRAW(SYMBOL, ADDRESS, WORDS, ANSWER) \
    void SYMBOL(uint8_t *ram, R5900Context *c, PS2Runtime *) { note(c, ADDRESS, WORDS, 0); noteMemory(ram, kFrom, kTo); noteMemory(ram, kTestGp - 0x4C50u, kTestGp - 0x4440u); back(c, ANSWER); }
DRAW(RwCameraBeginUpdate_0x4c9d10, 0x4c9d10u, 1, g_beginAnswer)
DRAW(librpworld_baworld_0049a250_0x49a250, 0x49a250u, 1, 0u)
DRAW(k_clump_001a7b50_0x1a7b50, 0x1a7b50u, 2, 0u)
DRAW(k_clump_001a8140_0x1a8140, 0x1a8140u, 2, 0u)
DRAW(k_clump_001a88e0_0x1a88e0, 0x1a88e0u, 1, 0u)
void RwCameraEndUpdate_0x4c9d00(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    note(c, 0x4c9d00u, 1, 0);
    noteMemory(ram, kFrom, kTo);
    if (g_mischief) // a light touches a part afterwards
        set32(ram, 0x501000u + 0x2Cu, 0x503F00u), set32(ram, 0x503F00u, 0x501000u + 0x2Cu), set32(ram, 0x503F04u, 0x501000u + 0x2Cu),
            set32(ram, 0x503EF4u, 0x503F40u), set32(ram, 0x503EF8u, 0x503F40u);
    back(c, 1u);
}
// Only for cases that do not happen here
void librwcore_babinmtx_004c1c50_0x4c1c50(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); }
void librwcore_babinmtx_004c1d10_0x4c1d10(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); }
void RwMatrixMultiply_0x4c2f30(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); }
void letGo(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, 0x300010u, 2, 0); back(c, 0u); }
void RpSkyRenderStateSet_0x4d7f60(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, 2u, 2, 0); back(c, 1u); }
void setState(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, 1u, 2, 0); back(c, 1u); }
namespace p3fes_native_frame_cuts
{
bool setStateNow(uint8_t *, uint32_t state, uint32_t value)
{
    if (g_nativeStates && !g_quiet)
        g_log.insert(g_log.end(), {1u, state, value});
    return g_nativeStates;
}
bool setSkyStateNow(uint8_t *, uint32_t state, uint32_t value)
{
    if (g_nativeStates && !g_quiet)
        g_log.insert(g_log.end(), {2u, state, value});
    return g_nativeStates;
}
}

int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    g_code = {
        {0x1B3E50u, &k_fldrc_001b3e50_0x1b3e50}, {0x1B4720u, &k_fldrc_001b4720_0x1b4720}, {0x19D3F0u, &K_Assert_0x19d3f0},
        {0x19FD40u, &K_Scene_GetFldAmbLightColor_0x19fd40}, {0x3B5D50u, &MT_Scene_GetResListHead_0x3b5d50}, {0x4944B0u, &RpLightSetColor_0x4944b0},
        {0x49C160u, &RpWorldAddCamera_0x49c160}, {0x4C3760u, &RwMatrixTransform_0x4c3760}, {0x19FD70u, &k_sceneDraw_0019fd70_0x19fd70},
        {0x19FDA0u, &k_sceneDraw_0019fda0_0x19fda0}, {0x198560u, &kwlnGetAmbientLight_0x198560}, {0x198570u, &kwlnGetDirectionalLight_0x198570},
        {0x198540u, &kwlnGetWorld_0x198540}, {0x198610u, &kwlnSetFlags_0x198610}, {0x198580u, &kwln_00198580_0x198580},
        {0x49C1B0u, &librpworld_baworobj_0049c1b0_0x49c1b0}, {0x49C3D0u, &librpworld_baworobj_0049c3d0_0x49c3d0},
        {0x49C480u, &librpworld_baworobj_0049c480_0x49c480}, {0x4CB270u, &librwcore_baframe_004cb270_0x4cb270},
        {0x4CB7F0u, &librwcore_baframe_004cb7f0_0x4cb7f0}, {0x3B5430u, &resrcMngGetListHead_0x3b5430},
    };
    for (const auto &[address, code] : g_code)
        slot(address) = code;
    slot(0x4C9D10u) = &RwCameraBeginUpdate_0x4c9d10;
    slot(0x4C9D00u) = &RwCameraEndUpdate_0x4c9d00;
    slot(0x49A250u) = &librpworld_baworld_0049a250_0x49a250;
    slot(0x1A7B50u) = &k_clump_001a7b50_0x1a7b50;
    slot(0x1A8140u) = &k_clump_001a8140_0x1a8140;
    slot(0x1A88E0u) = &k_clump_001a88e0_0x1a88e0;
    slot(0x4D7F60u) = &RpSkyRenderStateSet_0x4d7f60;
    slot(kSetter) = &setState;
    slot(0x300010u) = &letGo;
    CHECK(install(runtime));
    Dice dice(5);
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    uint8_t *ram = a.data();
    constexpr uint32_t gp = kTestGp, light = 0x501000u, world = 0x501200u, camera = 0x501500u, frames = 0x501700u, field = 0x501C00u, scene = 0x502000u;
    const auto addLight = [&](uint32_t w, uint32_t l) { // to the world's list
        const uint32_t list = w + (ram[l + 1u] < 0x80u ? 0x3Cu : 0x34u), first = at32(ram, list);
        set32(ram, l + 0x34u, first);
        set32(ram, l + 0x38u, list);
        set32(ram, first + 4u, l + 0x34u);
        set32(ram, list, l + 0x34u);
        set32(ram, l + 0x44u, w);
    };
    const auto make = [&](bool plain) {
        const auto rare = [&](uint32_t n) { return !plain && dice.pick(n) == 0u; };
        for (uint32_t i = kFrom; i < kTo; i += 4u)
            set32(ram, i, dice.any());
        set32(ram, gp - 0x57B0u, 0x502400u);
        set32(ram, 0x502408u, 0x502500u);
        set32(ram, 0x502530u, scene);
        for (uint32_t i = 0; i < 24u; ++i)
            setReal(ram, scene + 0x100u + 4u * i, dice.between(0.0f, 1.5f));
        if (dice.pick(3) == 0u)
            set32(ram, scene + 0x104u, at32(ram, scene + 0x100u)), set32(ram, scene + 0x108u, at32(ram, scene + 0x100u));
        set32(ram, 0x960090u, kSetter);
        set32(ram, gp - 0x4488u, 0x70u);
        set32(ram, gp - 0x447Cu, 0x44u);
        set32(ram, gp - 0x4478u, 0x20u);
        set32(ram, 0x96018Cu, 0x300010u);
        set32(ram, 0x960094u, 0x503F80u);
        // the list of frames that have moved
        set32(ram, 0x96012Cu, 0x96012Cu);
        set32(ram, 0x960130u, 0x96012Cu);
        for (uint32_t i = 0; i < 5u; ++i)
        {
            const uint32_t f = frames + 0xC0u * i;
            set32(ram, f + 0xA0u, dice.pick(2) ? f : frames + 0xC0u * dice.pick(5));
            ram[f + 3u] = 0u;
        }
        for (uint32_t w : {world, world + 0x80u, world + 0x100u, world + 0x180u})
            for (uint32_t offset : {0x34u, 0x3Cu})
                set32(ram, w + offset, w + offset), set32(ram, w + offset + 4u, w + offset);
        const uint32_t index = dice.pick(2);
        set32(ram, gp - 0x4C24u, index);
        set32(ram, gp - 0x4C50u + 4u * index, world);
        for (uint32_t i = 0; i < 3u; ++i)
        {
            const uint32_t l = light + 0x80u * i;
            set32(ram, gp - 0x4C48u + 4u * i, l);
            ram[l + 1u] = static_cast<uint8_t>(dice.pick(4) ? 1u + dice.pick(2) : 0x80u + dice.pick(3));
            set32(ram, l + 4u, frames + 0xC0u * (1u + i));
            set32(ram, l + 0x2Cu, l + 0x2Cu);
            set32(ram, l + 0x30u, l + 0x2Cu);
            addLight(world, l);
        }
        set32(ram, camera + 4u, frames);
        set32(ram, camera + 0x7Cu, rare(5) ? 0u : world);
        set32(ram, camera + 0x78u, dice.any());
        if (rare(15)) // a light that touches something
            set32(ram, light + 0x2Cu, 0x503F00u), set32(ram, 0x503F00u, light + 0x2Cu), set32(ram, 0x503F04u, light + 0x2Cu), set32(ram, 0x503EF4u, 0x503F40u),
                set32(ram, 0x503EF8u, 0x503F40u);
        const uint32_t kind = plain ? 0u : (dice.pick(2) ? 0u : 1u) | std::array<uint32_t, 4>{0u, 0x80000000u, 0x40000000u, 0xC0000000u}[dice.pick(4)];
        set32(ram, field, (dice.any() & 0x3FFFFFFEu) | kind);
        set32(ram, field + 8u, rare(8) && !(kind & 1u) ? 0u : world + 0x80u);
        set32(ram, field + 0xCu, rare(4) && !(kind & 1u) ? 0u : world + 0x100u);
        set32(ram, field + 0x10u, rare(4) ? 0u : world + 0x180u);
        set32(ram, field + 0x14u, plain ? 4u : dice.pick(9));
        for (uint32_t i = 0; i < 32u; ++i)
        {
            set32(ram, field + 0x18u + 4u * i, 0x600000u + i * 0x100u);
            set32(ram, field + 0x98u + 4u * i, rare(3) ? 0u : 0x610000u + i * 0x100u);
        }
        set32(ram, gp - 0x4C1Cu, plain ? 1u : dice.pick(2));
        for (uint32_t o : {0x4C0Cu, 0x4C18u, 0x4C14u, 0x4C10u, 0x4BD0u})
            set32(ram, gp - o, dice.any());
    };
    make(false);
    b = a;
    constexpr uint32_t used[][2]{{kFrom, kTo}, {gp - 0x8000u, gp}, {0x960000u, 0x960200u}, {kStackTop - 0x1000u, kStackTop}};
    unsigned long long logged = 0u;
    for (g_round = 0; g_round < 15000; ++g_round)
    {
        make(false);
        const bool first = dice.pick(2);
        const uint32_t entry = first ? kSolid : kClear;
        g_waits = dice.pick(3) == 0u;
        g_beginAnswer = dice.pick(12) != 0u;
        g_mischief = dice.pick(20) == 0u;
        g_count = dice.pick(17);
        const uint32_t count = g_count;
        setEnabled(dice.pick(40) != 0u);
        for (const auto &u : used)
            std::memcpy(b.data() + u[0], ram + u[0], u[1] - u[0]);
        const R5900Context start = dice.context(entry, {camera, field});
        R5900Context x = start, y = start;
        g_nativeStates = false;
        runToEnd(ram, x, &runtime, first ? g_solid : g_clear);
        const auto log = g_log;
        logged += log.size();
        g_nativeStates = dice.pick(3) != 0u;
        g_count = count;
        runToEnd(b.data(), y, &runtime, slot(entry));
        CHECK(sameLog(log, g_log));
        CHECK(sameSaved(x, y));
        const uint32_t sp = getRegU32(&start, 29);
        for (const auto &u : used)
            CHECK(sameMemory(a, b, u[0], u[1], sp));
        if (g_round % 1000 == 999)
            CHECK(sameMemory(a, b, 0u, PS2_RAM_SIZE, sp));
    }
    logCounters();
    std::printf("words written down %llu, waits %u\n", logged, g_waited);
    setEnabled(true);
    g_waits = false;
    g_mischief = 0u;
    g_quiet = g_nativeStates = true;
    g_beginAnswer = 1u;
    make(true);
    for (const uint32_t entry : {kSolid, kClear})
    {
        const R5900Context start = dice.context(entry, {camera, field});
        double took[2];
        for (int on = 0; on < 2; ++on)
        {
            const auto fn = on ? slot(entry) : entry == kSolid ? g_solid : g_clear;
            const auto t = std::chrono::steady_clock::now();
            for (int i = 0; i < 20000; ++i)
            {
                R5900Context c = start;
                fn(ram, &c, &runtime);
            }
            took[on] = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t).count() / 20000.0;
        }
        std::printf("0x%X with four clumps: guest code %.2f us, native %.2f us (functions around it answer at once)\n", entry, took[0], took[1]);
    }
    std::printf("PASS\n");
}
