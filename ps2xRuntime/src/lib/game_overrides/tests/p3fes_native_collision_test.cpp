// The quick "touches nothing" check of p3fes_native_collision.cpp against the generated collision queries, on random meshes
// with and without a tree. Build as p3fes_native_frames_test.cpp.
#include "librpcollis_collquery_00461ea0_0x461ea0.cpp"
#include "librpcollis_collquery_00462bb0_0x462bb0.cpp"
#include "librpcollis_ctdata_00461900_0x461900.cpp"
#include "SimpleGeomForAllTriIntsecSphere_0x461d00.cpp"
#include "librtanim_rtanim_004bae00_0x4bae00.cpp"
#include "../p3fes_native_collision.cpp"
#include <chrono>
#include <numeric>
#include <random>
#include <vector>
using namespace p3fes_native_collision;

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
const uint32_t g_ps2RecompiledFunctionTableBase = 0x460000, g_ps2RecompiledFunctionTableEnd = 0x4d0000;
const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0x70000 / 4;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[0x70000 / 4]{};
Fn g_stepSlot = nullptr; // the function for one step of a walk has a test of its own (p3fes_native_step_test.cpp)
Fn &slot(uint32_t pc) { return pc == kStep ? g_stepSlot : g_ps2RecompiledFunctionTable[(pc - 0x460000) / 4]; }
bool PS2Runtime::hasFunction(uint32_t pc) const { return (pc == kStep || pc >= 0x460000) && pc < 0x4d0000 && slot(pc); }
PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t pc) { return hasFunction(pc) ? slot(pc) : nullptr; }
bool PS2Runtime::replaceFunction(uint32_t pc, RecompiledFunction fn) { slot(pc) = fn; return true; }
bool PS2Runtime::dispatchGuestBranch(uint8_t *ram, R5900Context *c, uint32_t target, uint32_t, uint32_t ret, GuestBranchKind, const char *)
{
    c->pc = target;
    lookupFunction(target)(ram, c, this);
    return c->pc == ret;
}
#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

std::vector<uint8_t> ram(PS2_RAM_SIZE + 64u);
template <class T> void put(uint32_t at, T v) { std::memcpy(ram.data() + at, &v, sizeof v); }
unsigned g_hits = 0u, g_stopAfter = 0u;
uint64_t g_seen = 0u; // what the callback was given
void see(const void *p, size_t n) { for (size_t i = 0; i < n; ++i) g_seen = (g_seen ^ static_cast<const uint8_t *>(p)[i]) * 0x100000001b3ull; }
void hit(uint8_t *, R5900Context *c, PS2Runtime *)
{
    ++g_hits;
    const uint32_t info = GPR_U32(c, 5), given[2] = {GPR_U32(c, 4), GPR_U32(c, 6)};
    see(given, 8u);
    see(&c->f[12], 4u);
    see(ram.data() + info, 0x28u);
    SET_GPR_U32(c, 2, g_stopAfter == 0u || g_hits < g_stopAfter ? 1u : 0u);
    c->pc = GPR_U32(c, 31);
}

int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    constexpr uint32_t gp = 0x7d2cf0u, geometry = 0x10000u, morph = 0x11000u, tree = 0x12000u, query = 0x13000u, faces = 0x100000u, points = 0x200000u,
                       splits = 0x400000u, order = 0x500000u, callback = 0x4c0000u, back = 0x4c0004u;
    slot(kLine) = &librpcollis_collquery_00461ea0_0x461ea0;
    slot(kSphere) = &librpcollis_collquery_00462bb0_0x462bb0;
    slot(0x461900) = &librpcollis_ctdata_00461900_0x461900;
    slot(0x461d00) = &SimpleGeomForAllTriIntsecSphere_0x461d00;
    slot(0x4bae00) = &librtanim_rtanim_004bae00_0x4bae00;
    slot(callback) = &hit;
    slot(kStep) = &hit;
    CHECK(p3fes_native_collision::install(runtime) && p3fes_native_collision::install(runtime));
    std::mt19937 rng(461);
    const auto real = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
    const auto pick = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
    put(gp - 0x45C8u, 0x70u);
    put(geometry + 0x5Cu, morph);
    put(geometry + 0x2Cu, faces);
    put(morph + 0x14u, points);
    put(tree + 0x20u, splits);

    struct Tally { unsigned queries = 0, hit = 0, ruledOut = 0, needless = 0; } lines, spheres;
    double guestTime = 0, checkTime = 0, everyGuest = 0, everyHere = 0;
    unsigned long long looked = 0;
    for (int round = 0; round < 1500; ++round)
    {
        // A room: a grid of floor tiles, walls and loose triangles, in game units, with an offset as on a big floor.
        const float scale = round % 5 == 0 ? 1.f : round % 5 == 1 ? 3000.f : 300.f, far = pick(3) == 0 ? 9000.f : 0.f;
        std::vector<V3> v;
        const uint32_t count = 1u + pick(round % 4 == 0 ? 12u : round % 9 == 0 ? 3000u : 300u);
        const V3 shift{real(-far, far), real(-far, far) * 0.1f, real(-far, far)};
        for (uint32_t i = 0; i < count; ++i)
        {
            const V3 at = shift + V3{real(-6, 6) * scale, real(-1, 1) * scale, real(-6, 6) * scale};
            const uint32_t kind = pick(4);
            const float s = real(0.2f, 2.f) * scale;
            const V3 e = kind == 0 ? V3{s, 0, 0} : kind == 1 ? V3{0, s, 0} : V3{real(-1, 1) * s, real(-1, 1) * s, real(-1, 1) * s};
            const V3 f = kind == 0 ? V3{0, 0, s} : kind == 1 ? V3{s, 0, s} : V3{real(-1, 1) * s, real(-1, 1) * s, real(-1, 1) * s};
            v.push_back(at);
            const bool turned = pick(2) != 0;
            v.push_back(at + (turned ? e : f));
            v.push_back(pick(3000) == 0 ? at : at + (turned ? f : e)); // now and then without an area
        }
        for (uint32_t i = 0; i < v.size(); ++i)
            put(points + i * 12u, v[i]);
        for (uint32_t i = 0; i < count; ++i)
            for (uint32_t k = 0; k < 4u; ++k)
                put(faces + i * 8u + k * 2u, static_cast<uint16_t>(k < 3u ? i * 3u + k : 0u));
        put(geometry + 0x10u, count);
        const bool withTree = round % 3 != 0;
        put(geometry + 0x70u, withTree ? tree : 0u);
        std::vector<uint32_t> list(count);
        std::iota(list.begin(), list.end(), 0u);
        const auto low = [&](uint32_t t, uint32_t a) { return std::min({axis(v[t * 3], a * 4), axis(v[t * 3 + 1], a * 4), axis(v[t * 3 + 2], a * 4)}); };
        const auto high = [&](uint32_t t, uint32_t a) { return std::max({axis(v[t * 3], a * 4), axis(v[t * 3 + 1], a * 4), axis(v[t * 3 + 2], a * 4)}); };
        uint32_t used = 0u;
        const auto build = [&](auto &self, uint32_t from, uint32_t to) -> uint32_t { // returns the split
            const uint32_t here = used++, a = pick(3), middle = (from + to) / 2u;
            std::nth_element(list.begin() + from, list.begin() + middle, list.begin() + to, [&](uint32_t x, uint32_t y) { return low(x, a) + high(x, a) < low(y, a) + high(y, a); });
            for (uint32_t side = 0; side < 2u; ++side)
            {
                const uint32_t b = side ? middle : from, e = side ? to : middle, at = splits + here * 16u + side * 8u;
                float value = side ? 1e9f : -1e9f;
                for (uint32_t i = b; i < e; ++i)
                    value = side ? std::min(value, low(list[i], a)) : std::max(value, high(list[i], a));
                put(at, static_cast<uint8_t>(a * 4u | (side ? 2u : 1u)));
                put(at + 4u, value);
                if (e - b <= 4u)
                {
                    put(at + 1u, static_cast<uint8_t>(e - b));
                    put(at + 2u, static_cast<uint16_t>(b));
                }
                else
                {
                    put(at + 1u, static_cast<uint8_t>(0xFFu));
                    put(at + 2u, static_cast<uint16_t>(self(self, b, e)));
                }
            }
            return here;
        };
        if (count > 4u)
            build(build, 0u, count);
        const bool mapped = pick(4) != 0;
        if (!mapped) // the triangles themselves in the order of the leaves
            for (uint32_t i = 0; i < count; ++i)
                for (uint32_t k = 0; k < 3u; ++k)
                    put(faces + i * 8u + k * 2u, static_cast<uint16_t>(list[i] * 3u + k));
        for (uint32_t i = 0; i < count; ++i)
            put(order + i * 2u, static_cast<uint16_t>(list[i]));
        put(tree + 0x24u, mapped ? order : 0u);
        put(tree + 0x1Cu, static_cast<uint16_t>(count));
        put(tree + 0x1Eu, static_cast<uint16_t>(used));
        for (uint32_t a = 0; a < 3u; ++a)
        {
            float lo = 1e9f, hi = -1e9f;
            for (uint32_t i = 0; i < count; ++i)
                lo = std::min(lo, low(i, a)), hi = std::max(hi, high(i, a));
            put(tree + 4u + a * 4u, hi);
            put(tree + 0x10u + a * 4u, lo);
        }
        if (round % 2 == 0) // otherwise it has to notice by itself, for the geometry is the same one with other contents
            forget(geometry);
        else
            g_boxes[geometry].count = ~0u;
        for (int q = 0; q < 200; ++q)
        {
            const bool line = q % 2 == 0;
            V3 from = shift + V3{real(-7, 7) * scale, real(-1.5f, 1.5f) * scale, real(-7, 7) * scale};
            const uint32_t t = pick(count);
            const float r = real(0.05f, 0.6f) * scale;
            if (pick(3) == 0) // close to a triangle: its corner, edge or face, about one radius away
            {
                const float s = real(-0.1f, 1.1f), w = pick(2) ? 0.f : real(0.f, 1.f - std::clamp(s, 0.f, 1.f));
                const V3 e = v[t * 3 + 1] - v[t * 3], f = v[t * 3 + 2] - v[t * 3], n = cross(e, f);
                const float len = std::sqrt(dot(n, n));
                from = v[t * 3] + e * s + f * w + (len > 0 ? n * (r * real(0.99f, 1.01f) / len) : V3{0, r, 0});
            }
            put(query, from);
            if (line)
            {
                const uint32_t kind = pick(4);
                const V3 to = kind == 0 ? from + V3{0, -real(0, 3) * scale, 0} : kind == 1 ? from + V3{real(-4, 4) * scale, 0, 0}
                            : kind == 2 ? v[t * 3] + (v[t * 3 + 1] - v[t * 3]) * real(-0.01f, 1.01f) : from + V3{real(-3, 3) * scale, real(-1, 1) * scale, real(-3, 3) * scale};
                put(query + 12u, to);
            }
            else
                put(query + 12u, r);
            R5900Context g{};
            SET_GPR_U32((&g), 4, geometry);
            SET_GPR_U32((&g), 5, query);
            SET_GPR_U32((&g), 6, 0x14000u);
            SET_GPR_U32((&g), 7, callback);
            SET_GPR_U32((&g), 8, 0x15000u);
            SET_GPR_U32((&g), 28, gp);
            SET_GPR_U32((&g), 29, 0x1f00000u);
            SET_GPR_U32((&g), 31, back);
            g.pc = line ? kLine : kSphere;
            g_stopAfter = pick(3);
            R5900Context n = g;
            for (int k = 16; k < 24; ++k)
            {
                SET_GPR_U32((&g), k, rng());
                SET_GPR_U32((&n), k, GPR_U32((&g), k));
            }
            g.f[20] = n.f[20] = real(-9.f, 9.f);
            const bool plain = !line && !withTree;
            g_hits = 0u;
            g_seen = 0u;
            if (plain)
                slot(kEvery) = g_every;
            const auto t0 = std::chrono::steady_clock::now();
            (line ? g_line : g_sphere)(ram.data(), &g, &runtime);
            const auto t1 = std::chrono::steady_clock::now();
            const unsigned expected = g_hits;
            const uint64_t seen = g_seen;
            g_seen = 0u;
            if (plain)
                slot(kEvery) = &everyHook;
            CHECK(g.pc == back);
            Counts &counts = line ? g_lines : g_spheres;
            const auto missed = counts.missed;
            g_hits = 0u;
            const auto t2 = std::chrono::steady_clock::now();
            (line ? lineHook : sphereHook)(ram.data(), &n, &runtime);
            const auto t3 = std::chrono::steady_clock::now();
            CHECK(n.pc == back);
            if (g_hits != expected)
            {
                std::printf("FAILED round %d query %d: guest %u hits, native %u (tree %d, %u triangles)\n", round, q, expected, g_hits, withTree, count);
                return 1;
            }
            if (!line)
            {
                CHECK(g_seen == seen);
                CHECK(GPR_U64((&g), 2) == GPR_U64((&n), 2) || counts.missed != missed);
                for (int k : {16, 17, 18, 19, 20, 21, 22, 23, 28, 29, 30, 31})
                    CHECK(std::memcmp(&g.r[k], &n.r[k], 16u) == 0);
                CHECK(g.f[20] == n.f[20]);
                if (plain && expected != 0u)
                    everyGuest += std::chrono::duration<double, std::micro>(t1 - t0).count(), everyHere += std::chrono::duration<double, std::micro>(t3 - t2).count();
            }
            Tally &tally = line ? lines : spheres;
            const bool out = counts.missed != missed;
            ++tally.queries;
            tally.hit += expected != 0u;
            tally.ruledOut += out;
            tally.needless += expected == 0u && !out;
            if (out)
            {
                guestTime += std::chrono::duration<double, std::micro>(t1 - t0).count();
                checkTime += std::chrono::duration<double, std::micro>(t3 - t2).count();
            }
        }
    }
    for (const auto &[name, t] : {std::pair{"lines", lines}, std::pair{"spheres", spheres}})
        std::printf("%s: %u queries, %u hit, %u ruled out, %u handed over needlessly\n", name, t.queries, t.hit, t.ruledOut, t.needless);
    std::printf("queries ruled out: guest %.1f ms, check %.1f ms\n", guestTime / 1000, checkTime / 1000);
    std::printf("spheres that touch a mesh without a tree: guest %.1f ms, here %.1f ms; %llu queries, %llu triangles, %llu tested\n", everyGuest / 1000, everyHere / 1000, g_plain, g_plainTriangles, g_plainTested);
    CHECK(g_plain > 3000u);
    CHECK(lines.hit > 10000u && spheres.hit > 10000u && lines.ruledOut > 10000u && spheres.ruledOut > 10000u);
    std::puts("PASS");
}
