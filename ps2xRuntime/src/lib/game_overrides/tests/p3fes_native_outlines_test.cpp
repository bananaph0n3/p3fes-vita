// Host test of p3fes_native_outlines.cpp against the generated code: random curves, lists with and without room.
#include "librt2d_gstate_004aba20_0x4aba20.cpp"
#include "librt2d_gstate_004ab910_0x4ab910.cpp"
#include "librwcore_babinmtx_004c1e70_0x4c1e70.cpp"
#include "librwcore_balist_004c2120_0x4c2120.cpp"
#include "librwcore_babinmtx_004c1f70_0x4c1f70.cpp"
#include "../p3fes_native_outlines.cpp"
#include "p3fes_guest_test.h"
using namespace p3fes_native_outlines;
uint32_t g_grown = 0u;
void grow(uint8_t *ram, R5900Context *c, PS2Runtime *) // realloc: the list always lies at the same place here
{
    (void)ram;
    note(c, 1u, 2, 0);
    ++g_grown;
    back(c, getRegU32(c, 4));
}
#define ERROR(name) void name(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); }
ERROR(librwcore_babinmtx_004c1c50_0x4c1c50)
ERROR(librwcore_babinmtx_004c1d10_0x4c1d10)
// As runToEnd, but coming back to the first instruction of the hook is meant
void runBack(uint8_t *ram, R5900Context &c, PS2Runtime *runtime)
{
    curveHook(ram, &c, runtime);
    while (c.pc != kReturn)
        if (c.pc == kWait)
            c.pc = g_waitingFor;
        else
            std::prev(g_code.upper_bound(c.pc))->second(ram, &c, runtime);
}
int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    g_code = {{0x4ABA20u, &librt2d_gstate_004aba20_0x4aba20}, {0x4AB910u, &librt2d_gstate_004ab910_0x4ab910}, {0x4C1F70u, &librwcore_babinmtx_004c1f70_0x4c1f70}, {0x4C1E70u, &librwcore_babinmtx_004c1e70_0x4c1e70}, {0x4C2120u, &librwcore_balist_004c2120_0x4c2120}};
    for (const auto &[address, code] : g_code)
        slot(address) = code;
    constexpr uint32_t path = 0x600000u, list = 0x600100u, corners = 0x600200u, entries = 0x610000u, kGrow = 0x200100u;
    slot(kGrow) = &grow;
    g_curve = &librt2d_gstate_004aba20_0x4aba20;
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    Dice dice(3);
    double took[3] = {};
    unsigned long long points = 0u;
    for (g_round = 0; g_round < 4000; ++g_round)
    {
        uint8_t *ram = a.data();
        g_waits = g_round % 4 == 0;
        const uint32_t count = 1u + dice.pick(40), room = count + (dice.pick(3) ? 1100u : dice.pick(12));
        set32(ram, 0x960180u, kGrow);
        setReal(ram, 0x95EF60u, dice.pick(5) ? 1e-6f * dice.pick(1000) : 0.25f);
        set32(ram, path, list); set32(ram, list, entries); set32(ram, list + 4u, count); set32(ram, list + 8u, room); set32(ram, list + 12u, 24u);
        const auto real = [&] { return static_cast<float>(static_cast<int>(dice.pick(64000)) - 32000) / (dice.pick(2) ? 50.0f : 5000.0f); };
        for (uint32_t i = 0; i < 0x7000u; i += 4u) set32(ram, entries + i, i % 24u == 0u ? 1u : 0u);
        for (uint32_t i = 0; i < count * 24u; i += 4u) if (i % 24u) setReal(ram, entries + i, real());
        const int same = dice.pick(6); // corners on top of each other now and then
        for (uint32_t i = 0; i < 32u; i += 8u) { setReal(ram, corners + i, same == 0 && i ? 3.0f : real()); setReal(ram, corners + i + 4u, same == 0 && i ? 4.0f : real()); }
        if (dice.pick(2)) { set32(ram, corners, at32(ram, entries + (count - 1u) * 24u + 4u)); set32(ram, corners + 4u, at32(ram, entries + (count - 1u) * 24u + 8u)); }
        std::vector<uint8_t> c(0x20000u), before(ram + 0x600000u, ram + 0x620000u);
        if (g_round == 0) b = a;
        std::memcpy(b.data() + 0x600000u, ram + 0x600000u, 0x20000u);
        std::memcpy(b.data() + 0x950000u, ram + 0x950000u, 0x20000u);
        R5900Context x = dice.context(0x4ABA20u, {path, corners, dice.pick(9)}), y = x;
        const R5900Context start = x;
        std::memcpy(b.data() + kStackTop - 0x8000u, ram + kStackTop - 0x8000u, 0x8000u);
        const uint32_t seed = g_count;
        const auto t0 = std::chrono::steady_clock::now();
        runToEnd(ram, x, &runtime, &librt2d_gstate_004aba20_0x4aba20);
        const auto t1 = std::chrono::steady_clock::now();
        const auto log = g_log;
        // the halves come back to the hook, as in the game
        slot(0x4ABA20u) = &curveHook; g_count = seed; g_code[0x4ABA20u] = &curveHook;
        runBack(b.data(), y, &runtime);
        const auto t2 = std::chrono::steady_clock::now();
        slot(0x4ABA20u) = &librt2d_gstate_004aba20_0x4aba20; g_code[0x4ABA20u] = &librt2d_gstate_004aba20_0x4aba20;
        took[0] += std::chrono::duration<double, std::micro>(t1 - t0).count();
        took[1] += std::chrono::duration<double, std::micro>(t2 - t1).count();
        CHECK(sameSaved(x, y));
        CHECK(getRegU32(&x, 2) == getRegU32(&y, 2));
        set32(b.data(), list + 8u, at32(ram, list + 8u)); // room for: may differ
        CHECK(sameMemory(a, b, 0x600000u, 0x610000u + 24u * at32(ram, list + 4u), 0u));
        points += at32(ram, list + 4u) - count;
        {
            std::memcpy(c.data(), b.data() + 0x600000u, 0x20000u); // the answer
            std::memcpy(b.data() + 0x600000u, before.data(), 0x20000u);
            R5900Context z = start;
            slot(0x4ABA20u) = &curveHook; g_code[0x4ABA20u] = &curveHook;
            const auto t3 = std::chrono::steady_clock::now();
            runBack(b.data(), z, &runtime);
            took[2] += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t3).count();
            slot(0x4ABA20u) = &librt2d_gstate_004aba20_0x4aba20; g_code[0x4ABA20u] = &librt2d_gstate_004aba20_0x4aba20;
            set32(b.data(), list + 8u, at32(ram, list + 8u));
            CHECK(std::memcmp(c.data(), b.data() + 0x600000u, 0x10000u + 24u * at32(ram, list + 4u)) == 0 && sameSaved(x, z) && getRegU32(&x, 2) == getRegU32(&z, 2));
        }
    }
    std::printf("PASS: 4000 curves the same, %.1f points each, %u times grown, %llu left to the guest; guest %.2f us each, native %.2f, kept %.2f here; kept %llu times\n", points / 4000.0, g_grown, g_guest, took[0] / 4000, took[1] / 4000, took[2] / 4000, g_again);
}
