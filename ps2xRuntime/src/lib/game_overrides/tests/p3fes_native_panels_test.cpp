// Host test against the generated code. Build as p3fes_native_frames_test.cpp says.
#include "../p3fes_native_panels.cpp"
#include "bp_res_0021c3f0_0x21c3f0.cpp"
#include "bp_res_0021c450_0x21c450.cpp"
#include "bp_tex_0021cca0_0x21cca0.cpp"
#include "bp_tex_0021cce0_0x21cce0.cpp"
#include "bp_tex_0021d890_0x21d890.cpp"
#include "bp_tex_0021d8e0_0x21d8e0.cpp"
#include "bp_tex_0021d950_0x21d950.cpp"
#include "bpp_panel_0022df10_0x22df10.cpp"
#include "bpp_panel_0022e850_0x22e850.cpp"
#include "p3fes_guest_test.h"

using namespace p3fes_native_panels;

void K_Assert_0x19d3f0(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, 0x19D3F0u, 2, 0); c->pc = getRegU32(c, 31); }
void _rwSkySetRenderState_0x4d6b90(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, 0x4D6B90u, 2, 0); back(c, 1u); }
void RpSkyRenderStateSet_0x4d7f60(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, 0x4D7F60u, 2, 0); back(c, 1u); }
void triangle(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, 0x4ECCE0u, 5, 0); back(c, 1u); }
void bpp_panel_00232ea0_0x232ea0(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    note(c, 0x232EA0u, 1, 0);
    for (int r = 16; r < 22; ++r) // the caller's saved registers are the called function's to see
        if (!g_quiet)
            g_log.push_back(getRegU32(c, r));
    back(c, 0u);
}

uint32_t g_steps = ~0u; // native steps until one is refused
bool g_statesNow = true;
bool step(uint32_t who, uint32_t a, uint32_t b)
{
    if (g_steps == 0u)
        return false;
    --g_steps;
    if (!g_quiet)
        g_log.insert(g_log.end(), {who, a, b});
    return true;
}
namespace p3fes_native_frame_cuts
{
bool setStateNow(uint8_t *, uint32_t id, uint32_t value) { return step(0x4D6B90u, id, value); }
bool setSkyStateNow(uint8_t *, uint32_t id, uint32_t value) { return step(0x4D7F60u, id, value); }
bool setTextureNow(uint8_t *, uint32_t raster) { return step(0x4D6B90u, 1u, raster); }
bool statesNow() { return g_statesNow; }
}
void sprite(uint8_t *, uint32_t corners)
{
    if (!g_quiet)
        g_log.insert(g_log.end(), {0x4ECCE0u, corners, 4u, 0u, 1u, 2u, 0x4ECCE0u, corners, 4u, 0u, 2u, 3u});
}

int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    g_code = {
        {0x21C3F0u, &bp_res_0021c3f0_0x21c3f0}, {0x21C450u, &bp_res_0021c450_0x21c450}, {0x21CCA0u, &bp_tex_0021cca0_0x21cca0},
        {0x21CCE0u, &bp_tex_0021cce0_0x21cce0}, {0x21D890u, &bp_tex_0021d890_0x21d890}, {0x21D8E0u, &bp_tex_0021d8e0_0x21d8e0},
        {0x21D950u, &bp_tex_0021d950_0x21d950}, {0x22DF10u, &bpp_panel_0022df10_0x22df10}, {0x22E850u, &bpp_panel_0022e850_0x22e850},
    };
    for (const auto &[address, code] : g_code)
        slot(address) = code;
    slot(0x19D3F0u) = &K_Assert_0x19d3f0;
    slot(0x4D6B90u) = &_rwSkySetRenderState_0x4d6b90;
    slot(0x4D7F60u) = &RpSkyRenderStateSet_0x4d7f60;
    slot(0x4ECCE0u) = &triangle;
    slot(0x232EA0u) = &bpp_panel_00232ea0_0x232ea0;
    CHECK(install(runtime));
    setSpriteDraw(&sprite);
    Dice dice(41);
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    uint8_t *ram = a.data();
    constexpr uint32_t from = 0x500000u, end = 0x50C000u, all = 0x500100u, panel = 0x508004u;
    const auto make = [&](bool plain) {
        for (uint32_t i = panel; i < panel + 0x1100u; i += 4u)
            set32(ram, i, dice.any());
        // resources at 0x501000, their textures at 0x502000 + 0x800 n, headers behind them, rasters at the end
        set32(ram, kTestGp - 0x49ECu, all);
        for (uint32_t i = 0u; i < 0x200u; i += 4u)
            set32(ram, all + i, 0u);
        set32(ram, all + 4u, plain || dice.pick(20) ? 1u : 0u);
        const uint32_t many = 1u + dice.pick(3); // the table of three ends where the count is
        set32(ram, all + 0x44u, many);
        for (uint32_t i = 0u; i < 6u; ++i)
        {
            const uint32_t resource = 0x501000u + 0x10u * i, textures = 0x502000u + 0x800u * i;
            set32(ram, all + 0x1Cu + 4u * i, resource);
            if (i < 3u)
                set32(ram, all + 0x38u + 4u * i, 0x501000u + 0x10u * dice.pick(6));
            set32(ram, resource + 4u, textures);
            for (uint32_t t = 0u; t < 20u; ++t)
            {
                const uint32_t header = 0x505000u + 0x10u * (20u * i + t), rasters = 0x506000u + 0x10u * (20u * i + t);
                set32(ram, textures + 0x2Cu * t, header);
                set32(ram, textures + 0x2Cu * t + 8u, dice.pick(4));
                set32(ram, header + 8u, rasters);
                for (uint32_t k = 0u; k < 4u; ++k)
                    set32(ram, rasters + 4u * k, dice.any() & 0x1FFFFF0u);
            }
        }
        for (uint32_t i = 0u; i < 8u; ++i)
            set32(ram, all + 0x48u + 4u * i, 2u + i);
        set32(ram, panel, (dice.any() | 1u) & (plain || dice.pick(40) ? ~0u : ~1u));
        const uint16_t who = static_cast<uint16_t>(plain ? 2u : 1u + dice.pick(many + 1u));
        std::memcpy(ram + panel + 4u, &who, 2u);
        set32(ram, panel + 0x528u, plain ? 1u : dice.pick(30) ? 1u + dice.pick(5) : dice.any() % 9u);
        set32(ram, panel + 0x830u, dice.pick(2) ? 8u : dice.pick(11));
        if (!plain && dice.pick(40) == 0u) // a texture that lies outside of memory: the generated code sees memory as a ring
            set32(ram, 0x502000u + 0x800u * dice.pick(6) + 0x2Cu * dice.pick(11), 0x20505000u + 0x10u * dice.pick(100));
        set32(ram, 0x960090u, 0x4D6B90u);
        set32(ram, 0x96009Cu, 0x4ECCE0u);
    };
    make(false);
    b = a;
    const auto same = [&](const R5900Context &start) {
        const uint32_t sp = getRegU32(&start, 29);
        return sameMemory(a, b, from, end, sp) && sameMemory(a, b, kTestGp - 0x5000u, kTestGp, sp) && sameMemory(a, b, kStackTop - 0x1000u, kStackTop, sp) &&
               (g_round % 2000 != 1999 || sameMemory(a, b, 0u, PS2_RAM_SIZE, sp));
    };
    unsigned long long logged = 0u, refused = 0u;
    for (g_round = 0; g_round < 30000; ++g_round)
    {
        make(false);
        g_waits = dice.pick(3) == 0u;
        g_count = dice.pick(17);
        setEnabled(dice.pick(40) != 0u);
        g_statesNow = dice.pick(40) != 0u;
        std::memcpy(b.data() + from, ram + from, end - from);
        std::memcpy(b.data() + kTestGp - 0x5000u, ram + kTestGp - 0x5000u, 0x5000u);
        std::memcpy(b.data() + kStackTop - 0x1000u, ram + kStackTop - 0x1000u, 0x1000u);
        const R5900Context start = dice.context(kMember, {panel});
        R5900Context x = start, y = start;
        g_steps = ~0u;
        runToEnd(ram, x, &runtime, g_guestMember);
        const auto log = g_log;
        logged += log.size();
        g_steps = dice.pick(2) ? ~0u : dice.pick(32);
        refused += g_steps != ~0u;
        runToEnd(b.data(), y, &runtime, &member);
        CHECK(sameLog(log, g_log));
        CHECK(sameSaved(x, y));
        CHECK(same(start));
    }
    logCounters();
    std::printf("panels: words written down %llu, waits %u, rounds with a refused step %llu\n", logged, g_waited, refused);

    // the leaves: any numbers, any place of the source, also inside the sprite
    g_waits = false;
    const struct { uint32_t entry; PS2Runtime::RecompiledFunction guest, native; } leaves[3] = {
        {kColour, g_guestColour, &colour}, {kRectangle, g_guestRectangle, &rectangle}, {kCorners, g_guestCorners, &corners}};
    for (g_round = 0; g_round < 60000; ++g_round)
    {
        const auto &leaf = leaves[g_round % 3];
        const uint32_t sprite = 0x508100u + 4u * dice.pick(64);
        const uint32_t source = (dice.pick(3) ? 0x50A000u : 0x508080u) + (leaf.entry == kColour ? dice.pick(0x300) : 4u * dice.pick(0xC0));
        setEnabled(dice.pick(40) != 0u);
        for (uint32_t i = 0x508000u; i < 0x50A400u; i += 4u)
        {
            if (dice.pick(3))
                setReal(ram, i, dice.between(-700.0f, 700.0f));
            else
                set32(ram, i, dice.any());
            set32(b.data(), i, at32(ram, i));
        }
        const R5900Context start = dice.context(leaf.entry, {sprite, source});
        R5900Context x = start, y = start;
        std::memcpy(b.data() + kStackTop - 0x1000u, ram + kStackTop - 0x1000u, 0x1000u);
        runToEnd(ram, x, &runtime, leaf.guest);
        runToEnd(b.data(), y, &runtime, leaf.native);
        CHECK(sameSaved(x, y));
        CHECK(same(start));
    }
    logCounters();

    setEnabled(true);
    g_statesNow = true;
    g_quiet = true;
    g_steps = ~0u;
    make(true);
    const auto time = [&](const char *name, uint32_t entry, uint32_t a0, uint32_t a1, PS2Runtime::RecompiledFunction guest, PS2Runtime::RecompiledFunction native) {
        const R5900Context start = dice.context(entry, {a0, a1});
        double took[2];
        for (int on = 0; on < 2; ++on)
        {
            const auto t = std::chrono::steady_clock::now();
            for (int i = 0; i < 100000; ++i)
            {
                g_steps = ~0u;
                R5900Context c = start;
                (on ? native : guest)(ram, &c, &runtime);
            }
            took[on] = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t).count() / 100000.0;
        }
        std::printf("%s: guest code %.3f us, native %.3f us\n", name, took[0], took[1]);
    };
    time("panel without the drawing itself", kMember, panel, 0u, g_guestMember, &member);
    time("colour", kColour, 0x508100u, 0x50A000u, g_guestColour, &colour);
    time("rectangle", kRectangle, 0x508100u, 0x50A000u, g_guestRectangle, &rectangle);
    std::printf("PASS\n");
}
