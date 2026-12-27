// Host test: letters unpacked and put into the texture, against the generated code of 0x3B47B0 and 0x3B3F90. Build as
// p3fes_native_frames_test.cpp says.
#include "../p3fes_native_glyphs.cpp"
#include "fmGslCont_003b47b0_0x3b47b0.cpp"
#include "frFontRaster_003b3f90_0x3b3f90.cpp"
#include "p3fes_guest_test.h"
#include <array>
using namespace p3fes_native_glyphs;

constexpr uint32_t kPixels = 0x700000u, kPalette = 0x710000u;
uint32_t g_pixels = kPixels;
void copy(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    std::memmove(ram + getRegU32(c, 4), ram + getRegU32(c, 5), getRegU32(c, 6));
    c->pc = getRegU32(c, 31);
}
void lock(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, 1u, 3, 0); back(c, g_pixels); }
void unlock(uint8_t *ram, R5900Context *c, PS2Runtime *) { note(c, 2u, 1, 0); noteMemory(ram, kPixels, kPixels + 0x9000u); back(c, 0u); }
void lockPalette(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, 3u, 2, 0); back(c, kPalette); }
void unlockPalette(uint8_t *ram, R5900Context *c, PS2Runtime *) { note(c, 4u, 1, 0); noteMemory(ram, kPalette, kPalette + 0x40u); back(c, 0u); }
void memcpy_0x521250(uint8_t *ram, R5900Context *c, PS2Runtime *r) { copy(ram, c, r); }
void RwRasterLock_0x4ce200(uint8_t *ram, R5900Context *c, PS2Runtime *r) { lock(ram, c, r); }
void RwRasterUnlock_0x4cde00(uint8_t *ram, R5900Context *c, PS2Runtime *r) { unlock(ram, c, r); }
void RwRasterLockPalette_0x4cdf30(uint8_t *ram, R5900Context *c, PS2Runtime *r) { lockPalette(ram, c, r); }
void RwRasterUnlockPalette_0x4cde40(uint8_t *ram, R5900Context *c, PS2Runtime *r) { unlockPalette(ram, c, r); }
void K_Assert_0x19d3f0(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); }
void printf_0x5225a8(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); }

int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    g_code = {{kUnpack, &fmGslCont_003b47b0_0x3b47b0}, {kPlace, &frFontRaster_003b3f90_0x3b3f90}};
    for (const auto &[address, code] : g_code)
        slot(address) = code;
    slot(0x521250u) = &copy;
    slot(kLock) = &lock;
    slot(kUnlock) = &unlock;
    slot(0x4CDF30u) = &lockPalette;
    slot(0x4CDE40u) = &unlockPalette;
    CHECK(install(runtime));
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    uint8_t *ram = a.data();
    Dice dice(9);
    constexpr uint32_t font = 0x500000u, tree = 0x510000u, starts = 0x520000u, bits = 0x530000u, to = 0x600000u;
    unsigned long long bytes = 0u;
    double guestTime = 0.0, nativeTime = 0.0;
    const auto now = [] { return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    for (g_round = 0; g_round < 400; ++g_round)
    {
        // a random tree
        std::vector<std::array<uint16_t, 3>> nodes(1);
        std::vector<uint32_t> leaves{0u};
        std::vector<std::vector<bool>> path{{}};
        for (uint32_t n = 2u + dice.pick(100u); leaves.size() < n;)
        {
            const uint32_t i = dice.pick(leaves.size()), node = leaves[i];
            nodes[node][1] = nodes.size();
            nodes[node][2] = nodes.size() + 1u;
            nodes.push_back({});
            nodes.push_back({});
            leaves[i] = nodes.size() - 2u;
            leaves.push_back(nodes.size() - 1u);
            path.push_back(path[i]);
            path.back().push_back(true);
            path[i].push_back(false);
        }
        for (const uint32_t leaf : leaves)
            nodes[leaf] = {static_cast<uint16_t>(dice.any()), 0u, static_cast<uint16_t>(dice.pick(256u))};
        std::memcpy(ram + tree, nodes.data(), nodes.size() * 6u);
        std::vector<bool> stream(dice.pick(40u));
        const uint32_t letter = dice.pick(3000u), first = stream.size();
        for (uint32_t n = g_round % 20 ? 512u : 1u + dice.pick(600u); n != 0u; --n)
        {
            const auto &one = path[dice.pick(path.size())];
            stream.insert(stream.end(), one.begin(), one.end());
        }
        set32(ram, starts + letter * 4u, first);
        set32(ram, starts + letter * 4u + 4u, stream.size());
        for (uint32_t i = 0; i < stream.size() + 32u; i += 16u)
        {
            uint16_t v = 0u;
            for (uint32_t j = 0; j < 16u; ++j)
                v |= (i + j < stream.size() ? stream[i + j] : dice.pick(2u)) << j;
            std::memcpy(ram + bits + i / 8u, &v, 2u);
        }
        set32(ram, font, tree);
        set32(ram, font + 4u, starts);
        set32(ram, font + 8u, bits);
        for (uint32_t i = 0; i < 0x1000u; i += 4u)
            set32(ram, to + i, dice.any());
        // the order of the points in the texture: as in the game a mix of the 128 places, sometimes anything
        std::vector<uint16_t> order(128);
        for (uint32_t i = 0; i < 128u; ++i)
            order[i] = i;
        std::shuffle(order.begin(), order.end(), dice.rng);
        if (g_round % 7 == 0)
            for (auto &v : order)
                v = dice.any();
        std::memcpy(ram + kOrder, order.data(), 256u);
        for (uint32_t i = 0; i < 64u * 32u; i += 4u)
            set32(ram, 0x6A2130u + i, dice.any());
        const uint32_t glyph = 0x540000u;
        set32(ram, glyph + 0x14u, 0x541000u);
        g_waits = g_round % 3 == 0;
        g_pixels = g_round % 11 ? kPixels : 0x5FF000u; // over the letter: the guest's turn
        b = a;
        for (const bool place : {false, true})
        {
            const R5900Context start = place ? dice.context(kPlace, {glyph, to, dice.pick(32u)}) : dice.context(kUnpack, {to, letter, 0u, font});
            R5900Context x = start, y = start;
            const double t0 = now();
            const uint32_t count = g_count;
            runToEnd(ram, x, &runtime, place ? &frFontRaster_003b3f90_0x3b3f90 : &fmGslCont_003b47b0_0x3b47b0);
            const auto log = g_log;
            const double t1 = now();
            g_count = count;
            runToEnd(b.data(), y, &runtime, place ? &placeHook : &unpackHook);
            nativeTime += now() - t1;
            guestTime += t1 - t0;
            CHECK(sameLog(log, g_log));
            CHECK(sameSaved(x, y));
            CHECK(sameMemory(a, b, 0x400000u, 0x800000u, getRegU32(&start, 29)));
            if (!place)
            {
                CHECK(getRegU32(&x, 2) == getRegU32(&y, 2));
                bytes += getRegU32(&x, 2);
            }
        }
    }
    CHECK(g_waited > 50u);
    std::printf("ok: %llu bytes, per letter guest %.1f us, native %.1f us (with the test's checksums)\n", bytes, guestTime / 400.0, nativeTime / 400.0);
}
