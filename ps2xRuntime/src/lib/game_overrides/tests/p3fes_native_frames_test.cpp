// Differential test: the native functions of p3fes_native_frames.cpp against the generated ones, on random frame trees and
// animations. Build from outputs/p3fes-recompiled with RECOMP set to build-local/recomp-10e9d2fc09bb7152:
//   g++ -std=gnu++20 -O2 -msse4.1 -w -DPS2X_ENABLE_IOP_RPC_TRACE=0 -DPS2X_HAS_FFMPEG=0 -I ps2xRuntime/include -I $RECOMP \
//     -I ps2xRuntime/src/lib -I ps2xRuntime/src/lib/Kernel -I ps2xIOP/include <this file> -o frames_test
#include "librwcore_basync_004cf3b0_0x4cf3b0.cpp"
#include "RwMatrixMultiply_0x4c2f30.cpp"
#include "librtanim_rtanim_004b7240_0x4b7240.cpp"
#include "librtanim_rtanim_004b7fd0_0x4b7fd0.cpp"
#include "librtanim_rtanim_004b83d0_0x4b83d0.cpp"
#include "mdlManager_00314060_0x314060.cpp"
#include "mdlManager_00315010_0x315010.cpp"
#include "RwFrameForAllChildren_0x4cb6e0.cpp"
#include "kwlnTaskUpdate_0x193ec0.cpp"
#include "../p3fes_native_hanim.cpp"
#include "../p3fes_native_frames.cpp"
#include <algorithm>
#include <random>
#include <vector>
using namespace p3fes_native_frames;

#define SLOW(BITS, TYPE) \
    TYPE ps2SlowLoad##BITS(uint8_t *, R5900Context *, PS2Runtime *, uint32_t) { std::abort(); } \
    void ps2SlowStore##BITS(uint8_t *, R5900Context *, PS2Runtime *, uint32_t, TYPE) { std::abort(); }
SLOW(8, uint8_t)
SLOW(16, uint16_t)
SLOW(32, uint32_t)
SLOW(64, uint64_t)
SLOW(128, __m128i)
bool PS2Runtime::eeCheckpointSlow(uint32_t) noexcept { return false; }
void PS2Runtime::handleBreak(uint8_t *, R5900Context *) { std::abort(); }
unsigned g_resets;
void librtanim_rtanim_004b6ec0_0x4b6ec0(uint8_t *, R5900Context *c, PS2Runtime *) // SetCurrentAnim, not under test
{
    ++g_resets;
    c->pc = GPR_U32(c, 31);
}
void librphanim_rphanim_00466720_0x466720(uint8_t *ram, R5900Context *c, PS2Runtime *) // the id of a frame, as 0x466720 reads it
{
    uint32_t offset, id;
    std::memcpy(&offset, ram + GPR_U32(c, 28) - 0x45C0u, 4u);
    std::memcpy(&id, ram + GPR_U32(c, 4) + offset, 4u);
    SET_GPR_U32(c, 2, id);
    c->pc = GPR_U32(c, 31);
}
uint32_t g_taskLog;
template <int N> void noteCall(uint8_t *, R5900Context *c, PS2Runtime *) { g_taskLog = g_taskLog * 31u + N + GPR_U32(c, 4); c->pc = GPR_U32(c, 31); }
void kwlnGetFlags_0x198600(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    uint32_t v;
    std::memcpy(&v, ram + GPR_U32(c, 28) - 0x4BD0u, 4u);
    SET_GPR_S32(c, 2, v);
    c->pc = GPR_U32(c, 31);
}
void kwlnTaskDestroy_0x194280(uint8_t *ram, R5900Context *c, PS2Runtime *r) { noteCall<1>(ram, c, r); }
void kwlnTaskDestroyHierarchy_0x1941f0(uint8_t *ram, R5900Context *c, PS2Runtime *r) { noteCall<2>(ram, c, r); }
void memset_0x521408(uint8_t *ram, R5900Context *c, PS2Runtime *) { std::memset(ram + GPR_U32(c, 4), GPR_U32(c, 5), GPR_U32(c, 6)); c->pc = GPR_U32(c, 31); }
void memcpy_0x521250(uint8_t *ram, R5900Context *c, PS2Runtime *) { std::memcpy(ram + GPR_U32(c, 4), ram + GPR_U32(c, 5), GPR_U32(c, 6)); c->pc = GPR_U32(c, 31); }
// A task: what it answers, whether it changes its flags and whether it has to wait lie at 0x9000.
void taskBody(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    uint32_t w[4];
    std::memcpy(w, ram + 0x9000u, 16u);
    g_taskLog = g_taskLog * 31u + ram[0x7E0940u + 0x16u] + ram[0x7E0940u + 0x50u] + GPR_U32(c, 4);
    if (w[2])
        std::memcpy(ram + GPR_U32(c, 4) + 0x1Cu, &w[1], 4u);
    SET_GPR_S32(c, 2, w[0]);
    c->pc = w[3] ? 0x123450u : GPR_U32(c, 31);
}
const uint32_t g_ps2RecompiledFunctionTableBase = 0x180000, g_ps2RecompiledFunctionTableEnd = 0x530000;
const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0x3b0000 / 4;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[0x3b0000 / 4]{};
Fn &slot(uint32_t pc) { return g_ps2RecompiledFunctionTable[(pc - 0x180000) / 4]; }
bool PS2Runtime::hasFunction(uint32_t pc) const { return pc >= 0x180000 && pc < 0x530000 && slot(pc); }
PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t pc) { return hasFunction(pc) ? slot(pc) : nullptr; }
bool PS2Runtime::replaceFunction(uint32_t pc, RecompiledFunction fn) { slot(pc) = fn; return true; }
bool PS2Runtime::dispatchGuestBranch(uint8_t *ram, R5900Context *c, uint32_t target, uint32_t, uint32_t ret, GuestBranchKind, const char *)
{
    c->pc = target;
    lookupFunction(target)(ram, c, this);
    return c->pc == ret;
}

#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    std::mt19937 rng(7);
    const auto pick = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
    const auto real = [&](float r) { return std::uniform_real_distribution<float>(-r, r)(rng); };
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    const auto put = [&](uint32_t at, auto v) { std::memcpy(a.data() + at, &v, sizeof v); };
    slot(kMultiply) = &RwMatrixMultiply_0x4c2f30;
    slot(kSync) = &librwcore_basync_004cf3b0_0x4cf3b0;
    slot(kAddTime) = &librtanim_rtanim_004b7240_0x4b7240;
    slot(0x4b6ec0) = &librtanim_rtanim_004b6ec0_0x4b6ec0;
    slot(kInterpolate) = [](uint8_t *ram, R5900Context *c, PS2Runtime *) { // the guest's own code is not under test
        for (uint32_t i = 0; i < 7u; ++i)
            std::memcpy(ram + GPR_U32(c, 4) + 8u + 4u * i, &c->f[12], 4u);
        c->pc = GPR_U32(c, 31);
    };
    slot(kInterpolateLinear) = &librtanim_rtanim_004b7fd0_0x4b7fd0;
    slot(kInterpolateAngle) = &librtanim_rtanim_004b83d0_0x4b83d0;
    slot(kInterpolateHold) = &mdlManager_00314060_0x314060;
    slot(kFindById) = &mdlManager_00315010_0x315010;
    slot(kChildren) = &RwFrameForAllChildren_0x4cb6e0;
    slot(0x466720) = &librphanim_rphanim_00466720_0x466720;
    slot(kTask) = &kwlnTaskUpdate_0x193ec0;
    p3fes_native_hanim::install(runtime); // both sides use the native key interpolation
    slot(kSoundControl) = [](uint8_t *, R5900Context *c, PS2Runtime *) { c->pc = GPR_U32(c, 31); };
    slot(kFighterMoves) = slot(kSyncDirty) = slot(kSoundControl); // not under test here
    const Fn guestSync = slot(kSync), guestTime = slot(kAddTime);
    CHECK(p3fes_native_frames::install(runtime) && p3fes_native_frames::install(runtime));
    const Fn hookSync = slot(kSync), hookTime = slot(kAddTime);

    constexpr uint32_t kBack = 0x4b0000u; // a return address with no function
    const auto context = [&] {
        R5900Context c{};
        for (int i = 9; i < 13; ++i)
            c.vu0_vf[i] = _mm_set_ps(real(5), real(5), real(5), real(5));
        c.vu0_vf[0] = _mm_set_ps(1, 0, 0, 0);
        SET_GPR_U32((&c), 28, 0x7d2cf0u);
        SET_GPR_U32((&c), 29, 0x1f00000u);
        SET_GPR_U32((&c), 31, kBack);
        return c;
    };
    const auto compare = [&](uint32_t from, uint32_t to, int line) {
        for (uint32_t i = from; i < to; ++i)
            if (a[i] != b[i])
            {
                std::printf("FAILED line %d: byte %X guest %02X native %02X\n", line, i, a[i], b[i]);
                std::exit(1);
            }
    };

    // Frame trees. Every tree hangs below a parent that is up to date.
    for (int round = 0; round < 12000; ++round)
    {
        constexpr uint32_t base = 0x10000u;
        const bool deep = round % 40 == 1; // one long branch, also longer than the quick walk remembers
        const uint32_t count = 1u + (deep ? 100u + pick(60u) : pick(60u));
        p3fes_native_frames::setQuickTrees(deep || round % 4 != 0); // both walks
        const bool odd = round % 7 == 0; // values that leave the fast path of the multiplication
        std::vector<uint32_t> last(count + 1u, 0u);
        for (uint32_t i = 0; i <= count; ++i)
        {
            const uint32_t f = base + i * 0xB0u;
            std::memset(a.data() + f, 0, 0xB0u);
            for (uint32_t m : {0x10u, 0x50u})
                for (uint32_t k = 0; k < 16u; ++k)
                    put(f + m + 4u * k, odd && pick(40) == 0 ? (pick(2) ? 1e30f : 1e-25f) : real(k < 12u ? 1.5f : 900.f));
            put(f + 0x1Cu, static_cast<uint32_t>(rng() & 0x20003u));
            put(f + 0x5Cu, static_cast<uint32_t>(rng() & 0x20003u));
            a[f + 3u] = static_cast<uint8_t>(pick(3) == 0 ? 4u : 0u) | static_cast<uint8_t>(pick(2) * 8u);
            if (i == 0u)
                continue;
            const uint32_t p = i == 1u ? 0u : !deep && pick(4) == 0 ? pick(i - 1u) + 1u : i - 1u;
            const uint32_t parent = base + p * 0xB0u;
            put(f + 4u, parent);
            if (last[p] == 0u)
                put(parent + 0x98u, f);
            else
                put(base + last[p] * 0xB0u + 0x9Cu, f);
            last[p] = i;
        }
        b = a;
        R5900Context g = context(), n = g;
        SET_GPR_U32((&g), 4, base + 0xB0u);
        SET_GPR_U32((&g), 5, pick(3) == 0 ? 4u : pick(256));
        if (round % 50 == 0)
            SET_GPR_U32((&g), 4, 0u);
        n.r[4] = g.r[4];
        n.r[5] = g.r[5];
        g.pc = n.pc = kSync;
        slot(kSync) = guestSync;
        guestSync(a.data(), &g, &runtime);
        slot(kSync) = hookSync;
        hookSync(b.data(), &n, &runtime);
        CHECK(g.pc == kBack && n.pc == kBack);
        CHECK(GPR_U32((&g), 29) == GPR_U32((&n), 29));
        compare(base, base + (count + 1u) * 0xB0u, __LINE__);
    }
    CHECK(g_matrices > 40000u && g_quick > 100000u && g_again > 1000u && g_guestMatrices > 100u);
    std::printf("frame trees: matrices one by one %llu, in the quick walk %llu (made again %llu), by the guest %llu\n", g_matrices, g_quick, g_again, g_guestMatrices);

    // Animations: keys of all nodes sorted by time, each with the previous key of its node.
    unsigned natives = 0u;
    for (int round = 0; round < 4000; ++round)
    {
        constexpr uint32_t self = 0x20000u, animation = 0x40000u, keys = 0x50000u, data = 0x41000u, stride = 36u;
        const uint32_t kind = pick(4u), keySize = kind ? 32u : 24u;
        const uint32_t nodes = 1u + pick(40u), steps = 2u + pick(6u);
        const float duration = 2.0f;
        std::vector<std::pair<float, uint32_t>> order;
        for (uint32_t s = 0; s < steps; ++s)
            for (uint32_t i = 0; i < nodes; ++i)
                order.push_back({s == 0u ? 0.f : s + 1u == steps ? duration : duration * (s + 0.4f * real(1)) / (steps - 1u), i});
        std::stable_sort(order.begin(), order.end(), [](auto &x, auto &y) { return x.first < y.first; });
        std::vector<uint32_t> before(nodes, 0u);
        std::vector<std::vector<uint32_t>> own(nodes);
        // As in RenderWare: a key's place in the list is when the one before it runs out.
        std::vector<std::pair<float, std::pair<uint32_t, float>>> file;
        std::vector<float> at(nodes, 0.f);
        for (auto &[t, i] : order)
        {
            file.push_back({own[i].size() < 2u ? -1.f : at[i], {i, t}});
            at[i] = t;
            own[i].push_back(0u);
        }
        std::stable_sort(file.begin(), file.end(), [](auto &x, auto &y) { return x.first < y.first; });
        for (auto &o : own) o.clear();
        for (uint32_t k = 0; k < file.size(); ++k)
        {
            const uint32_t key = keys + k * keySize, i = file[k].second.first;
            for (uint32_t w = 0; w < keySize; w += 2u)
                put(key + w, static_cast<uint16_t>((rng() & 0x8000u) | (0x7000u + pick(0x900u))));
            for (uint32_t w = 8u; kind && w < keySize; w += 4u)
                put(key + w, pick(50u) == 0u ? 0.f : real(w == 8u ? 7.f : 300.f));
            put(key, before[i]);
            put(key + 4u, file[k].second.second);
            before[i] = key;
            own[i].push_back(key);
        }
        put(animation + 4u, static_cast<uint32_t>(file.size()));
        put(animation + 0xCu, duration);
        put(animation + 0x10u, keys);
        put(animation + 0x14u, data);
        for (uint32_t k = 0; k < 6u; ++k) put(data + 4u * k, real(20));
        std::memset(a.data() + self, 0, 0x4Cu + nodes * stride);
        put(self, animation);
        put(self + 8u, keys + 2u * nodes * keySize);
        put(self + 0x24u, stride);
        put(self + 0x28u, keySize);
        put(self + 0x2Cu, nodes);
        put(self + 0x44u, round % 40 == 0 ? 0x4b6ec0u : kind == 0u ? kInterpolate : kind == 1u ? kInterpolateLinear : kind == 2u ? kInterpolateAngle : kInterpolateHold);
        if (round % 3 == 0) put(self + 0x14u, 1.0f); // a callback time, with no callback set
        for (uint32_t i = 0; i < nodes; ++i)
        {
            put(self + 0x4Cu + i * stride, own[i][0]);
            put(self + 0x50u + i * stride, own[i][1]);
        }
        b = a;
        const uint32_t end = self + 0x4Cu + nodes * stride;
        for (int k = 0; k < 12; ++k)
        {
            R5900Context g = context(), n;
            SET_GPR_U32((&g), 4, self);
            g.f[12] = pick(12) == 0 ? 0.f : 0.3f * std::abs(real(1));
            n = g;
            g.pc = n.pc = kAddTime;
            guestTime(a.data(), &g, &runtime);
            const auto count = g_animations;
            hookTime(b.data(), &n, &runtime);
            natives += static_cast<unsigned>(g_animations - count);
            CHECK(g.pc == kBack && n.pc == kBack && GPR_U32((&g), 2) == GPR_U32((&n), 2));
            CHECK(GPR_U32((&g), 29) == GPR_U32((&n), 29) && GPR_U32((&n), 31) == kBack);
            compare(self, end, __LINE__);
        }
    }
    CHECK(natives > 30000u && g_guestAnimations > 1000u && g_guestKeys == 0u);

    // Looking for a frame by its id.
    unsigned hits = 0u;
    for (int round = 0; round < 20000; ++round)
    {
        constexpr uint32_t base = 0x10000u, search = 0x8000u;
        const uint32_t count = 1u + pick(50u), offset = 0xA4u;
        std::vector<uint32_t> last(count + 1u, 0u);
        for (uint32_t i = 0; i <= count; ++i)
        {
            const uint32_t f = base + i * 0xB0u;
            std::memset(a.data() + f, 0, 0xB0u);
            put(f + offset, pick(30u));
            if (i == 0u)
                continue;
            const uint32_t p = pick(i);
            put(last[p] == 0u ? base + p * 0xB0u + 0x98u : base + last[p] * 0xB0u + 0x9Cu, f);
            last[p] = i;
        }
        put(0x7d2cf0u - 0x45C0u, offset);
        put(search, 0u);
        put(search + 4u, pick(30u));
        b = a;
        R5900Context g = context(), n;
        SET_GPR_U32((&g), 4, base);
        SET_GPR_U32((&g), 5, kFindById);
        SET_GPR_U32((&g), 6, search);
        n = g;
        g.pc = n.pc = kChildren;
        slot(kChildren) = g_children;
        g_children(a.data(), &g, &runtime);
        slot(kChildren) = &childrenHook;
        const auto before = g_searches;
        childrenHook(b.data(), &n, &runtime);
        CHECK(g_searches == before + 1u && g.pc == kBack && n.pc == kBack && GPR_U32((&g), 2) == GPR_U32((&n), 2));
        compare(search, search + 8u, __LINE__);
        uint32_t found;
        std::memcpy(&found, a.data() + search, 4u);
        hits += found != 0u;
    }
    CHECK(hits > 5000u && hits < 19000u);

    // Tasks: pauses, pads, ends, and tasks that wait in the middle and are taken up by the guest.
    slot(0x198600) = &kwlnGetFlags_0x198600;
    slot(0x194280) = &kwlnTaskDestroy_0x194280;
    slot(0x1941f0) = &kwlnTaskDestroyHierarchy_0x1941f0;
    slot(0x521408) = &memset_0x521408;
    slot(0x521250) = &memcpy_0x521250;
    slot(0x190000) = &taskBody;
    unsigned gone = 0u, waited = 0u;
    for (int round = 0; round < 100000; ++round)
    {
        constexpr uint32_t task = 0x10000u, gp = 0x7d2cf0u;
        for (uint32_t k = 0; k < 0x60u; k += 4u) put(task + k, static_cast<uint32_t>(rng()));
        for (uint32_t k = 0; k < 0x100u; k += 4u) put(0x7E0940u + k, static_cast<uint32_t>(rng()));
        put(task + 0x1Cu, pick(4u) == 0u ? 2u + pick(2u) : pick(64u));
        put(task + 0x20u, pick(0x2000u));
        put(task + 0x34u, pick(6u) == 0u ? (pick(2u) ? 0u : 0xFFFFFFFFu) : 0x190000u);
        put(gp - 0x4BD0u, pick(4u) == 0u ? 0x40000000u : 0u);
        put(gp - 0x4C64u, pick(4u) == 0u);
        put(gp - 0x4C60u, pick(4u) == 0u);
        put(0x9000u, pick(3u) == 0u ? 0u : pick(3u) == 0u ? 0xFFFFFFFFu : 0x190000u + pick(4u) * 4u);
        put(0x9004u, 2u + pick(3u));
        put(0x9008u, pick(2u));
        const bool waits = pick(5u) == 0u;
        put(0x900Cu, static_cast<uint32_t>(waits));
        const auto copy = [&](uint32_t from, uint32_t size) { std::memcpy(b.data() + from, a.data() + from, size); };
        copy(0x9000u, 0x100u); copy(task, 0x100u); copy(0x7E0000u, 0x1000u); copy(gp - 0x5000u, 0x1000u);
        uint32_t logs[2];
        for (int side = 0; side < 2; ++side)
        {
            auto &ram = side ? b : a;
            R5900Context c = context();
            SET_GPR_U32((&c), 4, task);
            SET_GPR_U32((&c), 16, 0x5555u);
            c.pc = kTask;
            g_taskLog = 0u;
            (side ? &taskHook : g_task)(ram.data(), &c, &runtime);
            if (c.pc == 0x123450u) // what the scheduler does once the wait is over
            {
                ++waited;
                CHECK(waits);
                c.pc = kTaskReturn;
                kwlnTaskUpdate_0x193ec0(ram.data(), &c, &runtime);
            }
            CHECK(c.pc == kBack && GPR_U32((&c), 16) == 0x5555u && GPR_U32((&c), 29) == 0x1f00000u && GPR_U32((&c), 31) == kBack);
            logs[side] = g_taskLog * 2u + GPR_U32((&c), 2);
            gone += GPR_U32((&c), 2) == 0u;
        }
        CHECK(logs[0] == logs[1]);
        compare(task, task + 0x60u, __LINE__);
        compare(0x7E0940u, 0x7E0940u + 0x100u, __LINE__);
        compare(gp - 0x4D00u, gp - 0x4B00u, __LINE__);
    }
    CHECK(gone > 5000u && waited > 10000u && g_tasks == 100000u);

    // The sound command: one in 30 from the fade update, every one from elsewhere.
    unsigned sent = 0u;
    static unsigned *counter = &sent;
    g_soundControl = [](uint8_t *, R5900Context *c, PS2Runtime *) { ++*counter; c->pc = GPR_U32(c, 31); };
    for (int i = 0; i < 90; ++i)
    {
        R5900Context c{};
        SET_GPR_U32((&c), 31, i % 3 == 2 ? 0x123400u : kFadeReturn);
        c.pc = kSoundControl;
        soundControlHook(b.data(), &c, &runtime);
        CHECK(c.pc == GPR_U32((&c), 31));
    }
    CHECK(sent == 30u + 2u);
    logCounters();
    std::printf("PASS (%u animation steps native)\n", natives);
}
