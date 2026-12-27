// Host test: the moved frames at a camera begin (DirtyWalk in p3fes_native_frames.cpp) against the generated code of 0x4CF340,
// 0x4CF1B0, 0x4CEFB0 and 0x4CF0A0. The objects on the frames look at everything the guest code would show them: registers, the
// stack above, all matrices so far. Some change the trees, some have to wait. Build as p3fes_native_frames_test.cpp says.
#include "_rwFrameSyncDirty_0x4cf340.cpp"
#include "FrameSyncHierarchy_0x4cf1b0.cpp"
#include "FrameSyncHierarchyRecurse_0x4cefb0.cpp"
#include "FrameSyncHierarchyRecurseNoLTM_0x4cf0a0.cpp"
#include "RwMatrixMultiply_0x4c2f30.cpp"
#include "../p3fes_native_hanim.cpp"
#include "../p3fes_native_frames.cpp"
#include "p3fes_guest_test.h"
#include <algorithm>
#include <cfenv>
using namespace p3fes_native_frames;

constexpr uint32_t kTrees = 0x20000u, kSize = 0xB0u, kObjects = 0x60000u, kEnd = 0x70000u, kList = 0x96012Cu, kObject = 0x300000u, kObject2 = 0x300010u;
uint32_t g_frames, g_calls, g_changes, g_seed, g_changed;
uint32_t frameAt(uint32_t i) { return kTrees + i * kSize; }

// Everything the functions around a call have saved, from the inside out. The gaps between hold what was there before.
void noteStack(const uint8_t *ram, uint32_t sp, uint32_t ra)
{
    while (ra != kReturn)
    {
        uint32_t size, registers;
        switch (ra)
        {
        case 0x4CF014u: case 0x4CF044u: size = 0x70u, registers = 6u; break;
        case 0x4CF0E4u: case 0x4CF13Cu: case 0x4CF168u: size = 0x50u, registers = 4u; break;
        case 0x4CF20Cu: case 0x4CF22Cu: case 0x4CF294u: case 0x4CF2DCu: case 0x4CF308u: size = 0x60u, registers = 5u; break;
        case 0x4CF36Cu: size = 0x30u, registers = 2u; break;
        default: std::printf("return address %X\n", ra), std::exit(1);
        }
        for (uint32_t i = 0u; i < 4u * registers; ++i)
            g_log.push_back(at32(ram, sp + 4u * i));
        ra = at32(ram, sp + 16u * registers);
        g_log.push_back(ra);
        g_log.push_back(at32(ram, sp + 16u * registers + 4u));
        sp += size;
    }
}

template <uint32_t Name> void object(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    ++g_calls;
    note(c, Name, 1, 0);
    if (!g_quiet)
        noteStack(ram, getRegU32(c, 29), getRegU32(c, 31));
    for (int r : {2, 16, 17, 18, 19, 20, 21, 29, 31})
        g_log.push_back(getRegU32(c, r));
    noteMemory(ram, kTrees, kEnd);
    noteMemory(ram, kList, kList + 8u);
    if (g_changes != 0u && g_calls % g_changes == 0u) // something moves while the others are told
    {
        ++g_changed;
        std::mt19937 dice(g_seed + g_calls);
        const uint32_t f = frameAt(dice() % g_frames);
        switch (dice() % 4u)
        {
        case 0: ram[f + 3u] ^= static_cast<uint8_t>(4u); break;
        case 1: setReal(ram, f + 0x40u, 3.5f); break;
        case 2: set32(ram, f + 0x90u, f + 0x90u); break; // takes its objects away
        default: setReal(ram, f + 0x84u, -2.25f); break; // a world matrix
        }
    }
    back(c, 1u);
}

int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    g_code = {{0x4CF340u, &_rwFrameSyncDirty_0x4cf340}, {0x4CF1B0u, &FrameSyncHierarchy_0x4cf1b0}, {0x4CEFB0u, &FrameSyncHierarchyRecurse_0x4cefb0},
              {0x4CF0A0u, &FrameSyncHierarchyRecurseNoLTM_0x4cf0a0}, {0x4C2F30u, &RwMatrixMultiply_0x4c2f30}};
    for (const auto &[address, code] : g_code)
        slot(address) = code;
    g_syncDirty = &_rwFrameSyncDirty_0x4cf340;
    slot(kObject) = &object<1>;
    slot(kObject2) = &object<2>;
    Dice dice(50);
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b(a.size());
    uint8_t *ram = a.data();
    double took[2]{};
    unsigned long long frames = 0u, quietCalls = 0u;
    constexpr int rounds = 16000;
    for (g_round = 0; g_round < rounds; ++g_round)
    {
        std::fesetround(FE_TONEAREST);
        const bool plain = dice.pick(3) == 0u; // as in the game: no waits, no changes, few objects
        const bool odd = !plain && dice.pick(4) == 0u, deep = g_round % 40 == 7, misplaced = !plain && dice.pick(12) == 0u;
        g_frames = plain ? 40u : 1u + dice.pick(deep ? 200u : 60u);
        g_waits = !plain && dice.pick(2) != 0u;
        g_changes = !plain && dice.pick(3) == 0u ? 1u + dice.pick(6) : 0u;
        g_seed = dice.any();
        const auto number = [&] {
            if (odd && dice.pick(60) == 0u)
            {
                const uint32_t strange[8] = {0u, 0x80000000u, 0x00400000u, 0x7F7FFFFFu, 0x7F800000u, 0x20000000u, 0x60000000u, 0xFFC00000u};
                return strange[dice.pick(8)];
            }
            return ps2FloatBits(plain ? dice.between(-1.0f, 1.0f) : dice.between(-50.0f, 50.0f));
        };
        for (uint32_t i = kTrees; i < frameAt(g_frames); i += 4u)
            set32(ram, i, (i - kTrees) % kSize < 0x90u ? number() : dice.any());
        const uint32_t roots = 1u + dice.pick(std::min(g_frames, 4u));
        std::vector<uint32_t> last(g_frames, 0u); // the last child
        uint32_t objects = 0u;
        const uint32_t many = plain ? 25u : 1u + dice.pick(12);
        for (uint32_t i = 0; i < g_frames; ++i)
        {
            const uint32_t f = frameAt(i);
            ram[f] = 0u;
            ram[f + 3u] = static_cast<uint8_t>(dice.any() & (dice.pick(3) ? 0xFBu : 0xFFu));
            set32(ram, f + 0x98u, 0u);
            set32(ram, f + 0x9Cu, 0u);
            if (i >= roots)
            {
                const uint32_t p = deep && dice.pick(20) != 0u ? i - 1u : dice.pick(i);
                set32(ram, f + 4u, frameAt(p));
                set32(ram, last[p] != 0u ? last[p] + 0x9Cu : frameAt(p) + 0x98u, f);
                last[p] = f;
            }
            else
            {
                ram[f + 3u] = static_cast<uint8_t>((ram[f + 3u] & 0xF0u) | (plain ? 15u : dice.pick(4) == 0u ? dice.pick(16) : 1u + 4u * dice.pick(2)));
                const uint32_t next = i + 1u < roots ? frameAt(i + 1u) + 8u : kList, before = i != 0u ? frameAt(i - 1u) + 8u : kList;
                set32(ram, f + 4u, 0u);
                set32(ram, f + 8u, next);
                set32(ram, f + 12u, before);
            }
            uint32_t end = f + 0x90u;
            for (uint32_t n = dice.pick(many) == 0u ? 1u + dice.pick(3) : 0u; n != 0u; --n, ++objects)
            {
                const uint32_t link = kObjects + 32u * objects + 8u;
                set32(ram, end, link);
                set32(ram, link + 8u, dice.pick(2) ? kObject : kObject2);
                end = link;
            }
            set32(ram, end, f + 0x90u);
        }
        if (misplaced && g_frames > roots) // a branch that lies at an odd place
        {
            const uint32_t f = frameAt(g_frames - 1u), to = f + kSize + 8u;
            for (uint32_t i = roots; i < g_frames; ++i)
                for (uint32_t link : {0x98u, 0x9Cu})
                    if (at32(ram, frameAt(i) + link) == f)
                        set32(ram, frameAt(i) + link, to);
            for (uint32_t i = 0; i < roots; ++i)
                if (at32(ram, frameAt(i) + 0x98u) == f)
                    set32(ram, frameAt(i) + 0x98u, to);
            std::memmove(ram + to, ram + f, kSize);
            set32(ram, to + 0x90u, to + 0x90u);
        }
        set32(ram, kList, plain || dice.pick(20) != 0u ? frameAt(0) + 8u : kList);
        set32(ram, kList + 4u, frameAt(roots - 1u) + 8u);
        std::memcpy(b.data() + kTrees, ram + kTrees, kEnd - kTrees);
        std::memcpy(b.data() + kList, ram + kList, 8u);
        for (uint32_t i = kStackTop - 0x200u; i < kStackTop; i += 4u)
            set32(ram, i, dice.any());
        std::memcpy(b.data() + kStackTop - 0x200u, ram + kStackTop - 0x200u, 0x200u);
        const R5900Context start = dice.context(0x4CF340u, {});
        const uint32_t sp = GPR_U32((&start), 29);
        R5900Context x = start, y = start;
        for (int k = 9; k < 13; ++k) // the matrices' fourth numbers come from here
            x.vu0_vf[k] = y.vu0_vf[k] = _mm_set_ps(dice.between(-9.0f, 9.0f), 1.0f, 2.0f, 3.0f);
        std::fesetround(g_round % 2 ? FE_TOWARDZERO : FE_TONEAREST);
        g_quiet = false;
        if (plain)
            g_quiet = true;
        g_calls = 0u;
        const auto t0 = std::chrono::steady_clock::now();
        runToEnd(ram, x, &runtime, &_rwFrameSyncDirty_0x4cf340);
        const auto t1 = std::chrono::steady_clock::now();
        const auto guest = g_log;
        const uint32_t calls = g_calls;
        g_calls = 0u;
        const auto t2 = std::chrono::steady_clock::now();
        runToEnd(b.data(), y, &runtime, &syncDirtyHook);
        const auto t3 = std::chrono::steady_clock::now();
        CHECK(calls == g_calls);
        CHECK(sameLog(guest, g_log));
        CHECK(sameMemory(a, b, kTrees, kEnd, sp) && sameMemory(a, b, kList, kList + 8u, sp) && sameMemory(a, b, sp, kStackTop, sp));
        CHECK(sameSaved(x, y));
        CHECK(GPR_U64((&x), 2) == GPR_U64((&y), 2));
        frames += g_frames;
        quietCalls += calls;
        if (plain)
        {
            took[0] += std::chrono::duration<double, std::micro>(t1 - t0).count();
            took[1] += std::chrono::duration<double, std::micro>(t3 - t2).count();
        }
    }
    CHECK(g_dirtyMatrices > 100000u && g_dirtyCalls > 20000u && g_dirtyGuest > 1000u && g_waited > 500u && g_changed > 1000u && g_again > 1000u);
    logCounters();
    std::printf("PASS: %llu frames, %llu objects told, %u waits, %u changes on the way; matrices made again %llu\n", frames, quietCalls, g_waited, g_changed, g_again);
    std::printf("as in the game: guest code %.1f ms, native %.1f ms\n", took[0] / 1000.0, took[1] / 1000.0);
}
