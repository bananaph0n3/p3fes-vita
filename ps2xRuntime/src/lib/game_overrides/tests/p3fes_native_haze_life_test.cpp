// Host test against the generated code. Build as p3fes_native_frames_test.cpp says.
#include "../p3fes_native_haze_life.cpp"
#include "mdlEffect_00349450_0x349450.cpp"
#include "_fpadd_parts_0x530f48.cpp"
#include "_fpmul_parts_0x531288.cpp"
#include "dpmul_0x531230.cpp"
#include "dpsub_0x5311c8.cpp"
#include "dptofp_0x5318a0.cpp"
#include "fabs_0x52e118.cpp"
#include "fptodp_0x530da0.cpp"
#include "ps2___make_dp_0x531870.cpp"
#include "ps2___make_fp_0x530d70.cpp"
#include "ps2___pack_d_0x530de0.cpp"
#include "ps2___pack_f_0x530c60.cpp"
#include "ps2___unpack_d_0x530eb8.cpp"
#include "ps2___unpack_f_0x530d18.cpp"
#include "p3fes_guest_test.h"
#include <cmath>

using namespace p3fes_native_haze_life;

void mdlEffect_00349260_0x349260(uint8_t *ram, R5900Context *c, PS2Runtime *) // a new place and age
{
    note(c, 0x349260u, 2, 0);
    const uint32_t sprite = getRegU32(c, 5);
    noteMemory(ram, sprite, sprite + 0x34u);
    setReal(ram, sprite + 4u, static_cast<float>(at32(ram, sprite + 0x20u) % 700u) / 100.0f - 3.5f);
    back(c, 0u);
}
void sinf_0x52e878(uint8_t *, R5900Context *c, PS2Runtime *)
{
    note(c, 0x52e878u, 0, 1);
    const float v = std::isfinite(c->f[12]) ? std::sin(c->f[12]) : 0.5f;
    back(c, 0u);
    c->f[0] = v;
}
namespace ps2_stubs
{
void fabs(uint8_t *, R5900Context *ctx, PS2Runtime *) { ctx->f[0] = ::fabsf(ctx->f[12]); } // as LibC.cpp has it
}
// What the game's own function does
void realFabs(uint8_t *, R5900Context *c, PS2Runtime *)
{
    SET_GPR_U64(c, 2, GPR_U64(c, 4) & 0x7FFFFFFFFFFFFFFFull);
    c->pc = getRegU32(c, 31);
}
namespace p3fes_native_frame_cuts
{
bool setStateNow(uint8_t *, uint32_t, uint32_t) { return false; }
bool setSkyStateNow(uint8_t *, uint32_t, uint32_t) { return false; }
}

int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    g_code = {
        {0x349450u, &mdlEffect_00349450_0x349450}, {0x530F48u, &_fpadd_parts_0x530f48}, {0x531288u, &_fpmul_parts_0x531288}, {0x531230u, &dpmul_0x531230},
        {0x5311C8u, &dpsub_0x5311c8}, {0x5318A0u, &dptofp_0x5318a0}, {0x530DA0u, &fptodp_0x530da0}, {0x531870u, &ps2___make_dp_0x531870},
        {0x530D70u, &ps2___make_fp_0x530d70}, {0x530DE0u, &ps2___pack_d_0x530de0}, {0x530C60u, &ps2___pack_f_0x530c60},
        {0x530EB8u, &ps2___unpack_d_0x530eb8}, {0x530D18u, &ps2___unpack_f_0x530d18},
    };
    for (const auto &[address, code] : g_code)
        slot(address) = code;
    slot(0x349260u) = &mdlEffect_00349260_0x349260;
    slot(0x52E878u) = &sinf_0x52e878;
    slot(kFabs) = &fabs_0x52e118;
    CHECK(install(runtime));
    Dice dice(21);
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    uint8_t *ram = a.data();
    constexpr uint32_t gp = kTestGp, state = 0x500000u, sprites = 0x500104u, end = 0x502000u;
    const auto constant = [&](uint32_t at, double v) { std::memcpy(ram + at, &v, 8u); };
    const auto make = [&](bool plain) {
        for (uint32_t i = 0x500000u; i < end; i += 4u)
            set32(ram, i, dice.any());
        // sine of an age between minus and plus half a circle; the strength falls with its distance from the middle
        const bool usual = plain || dice.pick(3) != 0u;
        setReal(ram, gp - 0x7E98u, 3.1415927f);
        constant(gp - 0x7FF0u, usual ? 3.141592653589793 : static_cast<double>(dice.between(-9.0f, 9.0f)) / 7.0);
        constant(gp - 0x7FE8u, usual ? 0.3183098861837907 : static_cast<double>(dice.between(-3.0f, 3.0f)) / 3.0);
        const uint32_t count = plain ? 25u : dice.pick(26);
        set32(ram, state, count);
        setReal(ram, state + 8u, dice.between(0.001f, 0.1f));
        setReal(ram, state + 0x18u, dice.between(0.0f, 0.5f));
        for (uint32_t i = 0; i < count; ++i)
        {
            const uint32_t s = sprites + 0x34u * i;
            set32(ram, s, plain || dice.pick(3) ? 0u : dice.pick(4));
            setReal(ram, s + 4u, dice.between(-3.2f, plain ? 3.1f : 3.3f));
            if (!plain && dice.pick(12) == 0u)
                set32(ram, s + 4u, (dice.any() & 0x807FFFFFu) | (0x70u + dice.pick(0x12u)) << 23u);
            if (!plain && dice.pick(60) == 0u)
                set32(ram, s + 4u, dice.any() & 0xBFFFFFFFu);
            if (!plain && dice.pick(60) == 0u)
                set32(ram, s + 4u, dice.pick(2) ? 0u : 0x80000000u);
        }
    };
    make(false);
    b = a;
    unsigned long long logged = 0u;
    for (g_round = 0; g_round < 20000; ++g_round)
    {
        make(false);
        slot(kFabs) = dice.pick(2) ? &realFabs : &fabs_0x52e118;
        g_waits = dice.pick(3) == 0u;
        g_count = dice.pick(17);
        const uint32_t count = g_count;
        setEnabled(dice.pick(40) != 0u);
        std::memcpy(b.data() + state, ram + state, end - state);
        std::memcpy(b.data() + gp - 0x8000u, ram + gp - 0x8000u, 0x8000u);
        std::memcpy(b.data() + kStackTop - 0x1000u, ram + kStackTop - 0x1000u, 0x1000u);
        const R5900Context start = dice.context(kEntry, {state, sprites});
        R5900Context x = start, y = start;
        runToEnd(ram, x, &runtime, g_guest);
        const auto log = g_log;
        logged += log.size();
        g_count = count;
        runToEnd(b.data(), y, &runtime, &hook);
        CHECK(sameLog(log, g_log));
        CHECK(sameSaved(x, y));
        const uint32_t sp = getRegU32(&start, 29);
        CHECK(sameMemory(a, b, state, end, sp) && sameMemory(a, b, gp - 0x8000u, gp, sp) && sameMemory(a, b, kStackTop - 0x1000u, kStackTop, sp));
        if (g_round % 2000 == 1999)
            CHECK(sameMemory(a, b, 0u, PS2_RAM_SIZE, sp));
    }
    logCounters();
    std::printf("words written down %llu, waits %u\n", logged, g_waited);
    setEnabled(true);
    g_waits = false;
    g_quiet = true;
    make(true);
    setReal(ram, state + 8u, 0.0f);
    const R5900Context start = dice.context(kEntry, {state, sprites});
    double took[2];
    for (int on = 0; on < 2; ++on)
    {
        const auto t = std::chrono::steady_clock::now();
        for (int i = 0; i < 10000; ++i)
        {
            R5900Context c = start;
            (on ? &hook : g_guest)(ram, &c, &runtime);
        }
        took[on] = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t).count() / 10000.0;
    }
    std::printf("25 sprites: guest code %.2f us, native %.2f us\nPASS\n", took[0], took[1]);
}
