// Host test against the generated code. Build as p3fes_native_frames_test.cpp says.
#include "../p3fes_native_haze.cpp"
#include "mdlEffect_0034abc0_0x34abc0.cpp"
#include "mdlEffect_0034a1d0_0x34a1d0.cpp"
#include "mdlEffect_0034a590_0x34a590.cpp"
#include "mdlEffect_00348da0_0x348da0.cpp"
#include "mdlEffect_00348760_0x348760.cpp"
#include "mdlEffect_00348340_0x348340.cpp"
#include "mdlEffect_003294d0_0x3294d0.cpp"
#include "mdlEffect_00329550_0x329550.cpp"
#include "mdlEffect_003295c0_0x3295c0.cpp"
#include "mdlEffect_00329630_0x329630.cpp"
#include "RpSkyRenderStateGet_0x4d81b0.cpp"
#include "RpSkyRenderStateSet_0x4d7f60.cpp"
#include "_rwSkySetRenderState_0x4d6b90.cpp"
#include "RpSkyTexCacheAccessRaster_0x4f1020.cpp"
#include "RpSkyTexCacheAccessSpeculate_0x4f0f30.cpp"
#include "kwlnGetMainCamera_0x198590.cpp"
#include <chrono>
#include <cmath>
#include <random>
#include <vector>

using namespace p3fes_native_haze;
const uint32_t g_ps2RecompiledFunctionTableBase = 0x100000;
const uint32_t g_ps2RecompiledFunctionTableEnd = 0x540000;
const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0x440000 / 4;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[g_ps2RecompiledFunctionTableSlotCount]{};
#define SLOW(BITS, TYPE) \
    TYPE ps2SlowLoad##BITS(uint8_t *, R5900Context *c, PS2Runtime *, uint32_t a) { std::printf("load %X at %X\n", a, c->pc); std::exit(1); } \
    void ps2SlowStore##BITS(uint8_t *, R5900Context *c, PS2Runtime *, uint32_t a, TYPE) { std::printf("store %X at %X\n", a, c->pc); std::exit(1); }
SLOW(8, uint8_t)
SLOW(16, uint16_t)
SLOW(32, uint32_t)
SLOW(64, uint64_t)
SLOW(128, __m128i)
bool PS2Runtime::eeCheckpointSlow(uint32_t) noexcept { return false; }
void PS2Runtime::handleBreak(uint8_t *, R5900Context *) { std::abort(); }
bool PS2Runtime::isStopRequested() const { return false; }
bool PS2Runtime::hasFunction(uint32_t pc) const { return pc >= 0x100000 && pc < 0x540000 && g_ps2RecompiledFunctionTable[(pc - 0x100000) / 4]; }
PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t pc) { return hasFunction(pc) ? g_ps2RecompiledFunctionTable[(pc - 0x100000) / 4] : nullptr; }
bool PS2Runtime::replaceFunction(uint32_t pc, RecompiledFunction fn) { g_ps2RecompiledFunctionTable[(pc - 0x100000) / 4] = fn; return true; }
bool PS2Runtime::dispatchGuestBranch(uint8_t *ram, R5900Context *c, uint32_t target, uint32_t, uint32_t ret, GuestBranchKind, const char *)
{
    c->pc = target;
    lookupFunction(target)(ram, c, this);
    return c->pc == ret;
}
#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d round %d: %s\n", __LINE__, g_round, #x); std::exit(1); } } while (0)

int g_round = 0;
constexpr uint32_t kPackets = 0x700000u, kPacketsEnd = 0x704000u, kWait = 0x200000u;
struct Shot
{
    bool masked;
    uint32_t raster, words[4];
    float corner[6][5];
    uint32_t colour[6];
};
std::vector<Shot> g_shots;
Shot g_pass[2];
bool g_masked = false, g_waits = false, g_quiet = false;
int g_refuse = 0; // which native answer is missing: 1 the states, 2 a texture, 3 the first pass, 4 the second pass
uint32_t g_waitingFor = 0u, g_waited = 0u, g_drawCount = 0u;
void back(R5900Context *c, uint32_t v0) { SET_GPR_U32(c, 2, v0); c->pc = getRegU32(c, 31); }
void trash(R5900Context *c) { for (int r : {3, 4, 5, 6, 7, 8, 9, 10}) SET_GPR_U32(c, r, 0xDEAD0000u + r); }
Shot stateNow(const uint8_t *ram, bool masked)
{
    Shot s{};
    s.masked = masked;
    s.raster = word(ram, kGp - 0x4234u);
    s.words[0] = word(ram, kGp - 0x4F30u);
    s.words[1] = word(ram, kAlpha) ^ word(ram, kAlpha + 4u) * 3u;
    s.words[2] = word(ram, kTest);
    s.words[3] = word(ram, kGp - 0x4290u) & 0x20u; // of this word the renderer reads this bit
    return s;
}
bool number(float v) { return (ps2FloatBits(v) & 0x7F800000u) != 0x7F800000u; }
void drawIndexed(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    CHECK(getRegU32(c, 4) == 3u && getRegU32(c, 6) == 4u && getRegU32(c, 7) == kIndices && getRegU32(c, 8) == 6u);
    const uint32_t v = getRegU32(c, 5);
    Shot s = stateNow(ram, g_masked);
    bool draws = true;
    for (int i = 0; i < 6; ++i)
    {
        uint16_t k;
        std::memcpy(&k, ram + kIndices + 2 * i, 2);
        for (int j = 0; j < 5; ++j)
            s.corner[i][j] = real(ram, v + 64u * k + std::array<uint32_t, 5>{0u, 4u, 8u, 16u, 20u}[j]);
        draws = draws && number(s.corner[i][0]) && number(s.corner[i][1]) && number(s.corner[i][2]);
        s.colour[i] = 0u;
        for (int j = 0; j < 4; ++j)
            s.colour[i] |= static_cast<uint32_t>(real(ram, v + 64u * k + 32u + 4u * j)) << (8 * j);
    }
    if (draws && !g_quiet)
        g_shots.push_back(s);
    ++g_drawCount;
    trash(c);
    if (g_waits && g_drawCount % 7u == 0u)
    {
        g_waitingFor = getRegU32(c, 31);
        c->pc = kWait;
        return;
    }
    back(c, 1u);
}
bool prepare(uint8_t *ram, int pass, bool alphaOnly)
{
    if (g_refuse == 3 + pass)
        return false;
    g_pass[pass] = stateNow(ram, alphaOnly);
    for (auto &corner : g_pass[pass].corner)
        corner[2] = real(ram, kDepth);
    return number(real(ram, kDepth));
}
void submit(int pass, const float (&xy)[4][2], const float (&uv)[4][2], uint32_t colour, const uint8_t (&order)[6])
{
    Shot s = g_pass[pass];
    for (int i = 0; i < 6; ++i)
    {
        s.corner[i][0] = xy[order[i]][0], s.corner[i][1] = xy[order[i]][1];
        s.corner[i][3] = uv[order[i]][0], s.corner[i][4] = uv[order[i]][1];
        s.colour[i] = colour;
    }
    if (!g_quiet)
        g_shots.push_back(s);
}
void maskOn(uint8_t *ram, R5900Context *c, PS2Runtime *r) { g_masked = true; mdlEffect_003294d0_0x3294d0(ram, c, r); }
void maskOff(uint8_t *ram, R5900Context *c, PS2Runtime *r) { g_masked = false; mdlEffect_00329550_0x329550(ram, c, r); }
void librwcore_palquant_004d59d0_0x4d59d0(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    if (word(ram, kGp - 0x42FCu) > kPacketsEnd - 0x1000u)
        put(ram, kGp - 0x42FCu, kPackets);
    trash(c);
    back(c, 1u);
}
void cosf_0x52e6d8(uint8_t *, R5900Context *c, PS2Runtime *) { c->f[0] = std::cos(c->f[12]); c->f[12] = 9.0f; trash(c); back(c, 7u); }
void sinf_0x52e878(uint8_t *, R5900Context *c, PS2Runtime *) { c->f[0] = std::sin(c->f[12]); c->f[12] = 9.0f; trash(c); back(c, 7u); }
// p3fes_native_texture_access.cpp answers for a raster in main memory
void accessRaster(uint8_t *ram, R5900Context *c, PS2Runtime *r)
{
    const uint32_t raster = getRegU32(c, 4), flags = getRegU32(c, 5);
    if ((ram[raster + 0x20u] & 7u) != 4u)
        return RpSkyTexCacheAccessRaster_0x4f1020(ram, c, r);
    put(ram, kGp - 0x4234u, raster);
    put(ram, 0x77F224u, raster);
    put(ram, 0x77F228u, flags);
    back(c, 1u);
}
void accessSpeculate(uint8_t *ram, R5900Context *c, PS2Runtime *r)
{
    if ((ram[getRegU32(c, 4) + 0x20u] & 7u) != 4u)
        return RpSkyTexCacheAccessSpeculate_0x4f0f30(ram, c, r);
    back(c, 1u);
}
R5900Context g_scratch;
namespace p3fes_native_frame_cuts
{
bool statesNow() { return g_refuse != 1; }
bool setTextureNow(uint8_t *ram, uint32_t raster)
{
    if (g_refuse == 2 && raster == word(ram, kPicture))
        return false;
    if ((ram[raster + 0x20u] & 7u) != 4u)
        return p3fes_native_haze::bindGsRaster(ram, raster);
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    SET_GPR_U32(&g_scratch, 28, kGp);
    SET_GPR_U32(&g_scratch, 29, 0x1F80000u);
    SET_GPR_U32(&g_scratch, 31, 0x123450u);
    SET_GPR_U32(&g_scratch, 4, 1u);
    SET_GPR_U32(&g_scratch, 5, raster);
    g_scratch.pc = 0x4D6B90u;
    _rwSkySetRenderState_0x4d6b90(ram, &g_scratch, reinterpret_cast<PS2Runtime *>(storage));
    return true;
}
}

int main()
{
    using namespace p3fes_native_haze;
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    const auto slot = [](uint32_t pc) -> PS2Runtime::RecompiledFunction & { return g_ps2RecompiledFunctionTable[(pc - 0x100000) / 4]; };
    slot(0x34ABC0u) = &mdlEffect_0034abc0_0x34abc0;
    slot(0x34A1D0u) = &mdlEffect_0034a1d0_0x34a1d0;
    slot(0x34A590u) = &mdlEffect_0034a590_0x34a590;
    slot(0x348DA0u) = &mdlEffect_00348da0_0x348da0;
    slot(0x348760u) = &mdlEffect_00348760_0x348760;
    slot(0x348340u) = &mdlEffect_00348340_0x348340;
    slot(0x3294D0u) = &maskOn;
    slot(0x329550u) = &maskOff;
    slot(0x3295C0u) = &mdlEffect_003295c0_0x3295c0;
    slot(0x329630u) = &mdlEffect_00329630_0x329630;
    slot(0x4D81B0u) = &RpSkyRenderStateGet_0x4d81b0;
    slot(0x4D7F60u) = &RpSkyRenderStateSet_0x4d7f60;
    slot(0x4D6B90u) = &_rwSkySetRenderState_0x4d6b90;
    slot(0x4F1020u) = &accessRaster;
    slot(0x4F0F30u) = &accessSpeculate;
    slot(0x198590u) = &kwlnGetMainCamera_0x198590;
    slot(0x4D59D0u) = &librwcore_palquant_004d59d0_0x4d59d0;
    slot(0x4EEB50u) = &drawIndexed;
    slot(0x52E6D8u) = &cosf_0x52e6d8;
    slot(0x52E878u) = &sinf_0x52e878;
    CHECK(install(runtime, {&prepare, &submit}));
    std::mt19937 rng(7);
    const auto pick = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
    const auto between = [&](float a, float b) { return a + (b - a) * static_cast<float>(rng() % 100000u) / 100000.0f; };
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    const auto put32 = [&](uint32_t address, uint32_t v) { std::memcpy(a.data() + address, &v, 4u); };
    const auto putReal = [&](uint32_t address, float v) { std::memcpy(a.data() + address, &v, 4u); };
    constexpr uint32_t effect = 0x500000u, settings = 0x500100u, look = 0x500200u, texture = 0x500300u, sprites = 0x500504u, camera = 0x500340u;
    constexpr uint32_t shape = 0x520000u, picture = 0x520100u, places = 0x530000u;
    unsigned shots = 0u, waits = 0u;
    const auto scene = [&](bool plain) {
        put32(effect + 0x20u, sprites);
        put32(effect + 0x24u, settings);
        put32(effect + 0x28u, look);
        put32(look + 8u, texture);
        put32(texture, shape);
        const uint32_t count = plain ? 40u : pick(9) ? pick(24) : 0u;
        put32(settings + 0xC0u, count);
        put32(settings + 0xCCu, plain || pick(12) ? rng() | 0x1000000u : rng() & 0xFFFFFFu);
        put32(kGp - 0x4C30u, camera);
        putReal(camera + 0x80u, between(0.5f, 40.0f));
        put32(kSetState, 0x4D6B90u);
        put32(kDrawIndexed, 0x4EEB50u);
        putReal(kDepth, between(100.0f, 16000000.0f));
        put32(kPicture, picture);
        putReal(kPictureWidth, plain || pick(20) ? 1024.0f : 0.0f);
        putReal(kPictureHeight, 512.0f);
        const uint16_t order[2][6]{{0, 1, 2, 0, 2, 3}, {0, 1, 3, 3, 1, 2}};
        std::memcpy(a.data() + kIndices, order[pick(2)], 12u);
        // the states before
        for (uint32_t offset : {0x4F30u, 0x4288u, 0x42B0u, 0x4290u, 0x4298u, 0x42B8u})
        {
            put32(kGp - offset, rng());
            put32(kGp - offset + 4u, rng());
        }
        put32(kGp - 0x423Cu, pick(2));
        put32(kGp - 0x4238u, pick(2));
        put32(kGp - 0x41D8u, pick(2));
        put32(kGp - 0x4338u, rng());
        put32(kGp - 0x4248u, 0x34u);
        put32(kGp - 0x42FCu, kPackets);
        // the texture cache
        put32(0x77F200u, plain || pick(8) ? 1u : 0u);
        put32(0x77F214u, places);
        put32(0x77F224u, std::array<uint32_t, 3>{0u, shape, picture}[pick(3)]);
        put32(0x77F228u, pick(10) ? 0u : 1u);
        put32(0x77F22Cu, rng());
        for (uint32_t raster : {shape, picture})
        {
            for (uint32_t i = 0; i < 0xC0u; i += 4u)
                put32(raster + i, rng());
            put32(raster + 4u, raster == shape || pick(6) == 0u ? 0x600000u : 0u);
            const uint32_t place = places + 12u * pick(200) + (pick(9) ? 0u : 4u);
            put32(place + 4u, rng());
            put32(raster + 0x34u + 0x58u, raster == picture && !plain && pick(12) == 0u ? 0u : place);
            a[raster + 0x20u] = raster == shape ? 4u : static_cast<uint8_t>((pick(9) ? 5u : pick(8)) | (pick(2) ? 0x80u : 0u));
            if (plain)
                a[raster + 0x20u] = raster == shape ? 4u : 0x85u;
            a[raster + 0x23u] = static_cast<uint8_t>(pick(3) ? 5u : 6u);
            if (pick(3))
                a[raster + 0x34u + 0x17u] = 0u;
            if (plain || pick(12))
                a[raster + 0x34u + 0x16u] &= 0x1Cu;
            // a place that must be looked for first belongs to other guest code
            if (word(a.data(), raster + 0x34u + 0x58u) == 0u)
                put32(raster + 4u, 0u);
        }
        const float angle = between(-7.0f, 7.0f);
        for (uint32_t n = 0; n < count; ++n)
        {
            const uint32_t s = sprites + n * kRecord;
            put32(s, plain ? 0u : pick(3) ? 0u : pick(2) ? pick(5) : 0x80000000u | rng());
            put32(s + 4u, rng());
            put32(s + 8u, rng());
            put32(s + 0xCu, rng());
            if (pick(5) == 0u && !plain)
                a[s + 0xFu] = 0u;
            putReal(s + 0x14u, pick(4) == 0u ? 0.0f : pick(3) == 0u ? angle : between(-9.0f, 9.0f));
            putReal(s + 0x18u, between(0.8f, 1.2f));
            const float x = between(plain ? 40.0f : -80.0f, plain ? 560.0f : 720.0f), y = between(plain ? 40.0f : -80.0f, plain ? 400.0f : 520.0f);
            const float w = pick(20) ? between(4.0f, 90.0f) : 0.0f, h = pick(20) ? between(4.0f, 90.0f) : 4000.0f;
            putReal(s + 0x1Cu, x);
            putReal(s + 0x20u, y);
            putReal(s + 0x24u, x - w);
            putReal(s + 0x28u, y - h);
            putReal(s + 0x2Cu, x + w);
            putReal(s + 0x30u, y + h);
            if (!plain && pick(25) == 0u)
                put32(s + 8u + 4u * pick(11), rng());
            if (!plain && pick(60) == 0u)
                put32(s + 0x24u + 4u * pick(4), 0x7F800000u | rng());
        }
    };
    const auto begin = [&](R5900Context &start, uint32_t entry) {
        for (int r = 1; r < 32; ++r)
            start.r[r] = _mm_set_epi32(rng(), rng(), rng(), rng());
        for (int r = 0; r < 32; ++r)
            start.f[r] = between(-100.0f, 100.0f);
        SET_GPR_U32(&start, 28, kGp);
        SET_GPR_U32(&start, 29, 0x1F00000u - 16u * pick(8));
        SET_GPR_U32(&start, 31, 0x123450u);
        SET_GPR_U32(&start, 4, effect);
        start.pc = entry;
    };
    b = a;
    // All that a round writes lies in here. The rest is compared now and then.
    constexpr uint32_t used[][2]{{0x500000u, 0x502000u}, {0x520000u, 0x521000u}, {places, places + 0x1000u}, {0x69C000u, 0x69D000u}, {kPackets, kPacketsEnd},
                                 {0x77F000u, 0x780000u}, {0x7CD000u, 0x7D3000u}, {0x957000u, 0x961000u}, {0x1EFE000u, 0x1F00100u}, {0x1F7F000u, 0x1F80000u}};
    for (g_round = 0; g_round < 12000; ++g_round)
    {
        scene(false);
        g_refuse = pick(4) ? 0 : 1 + pick(4);
        g_waits = pick(4) == 0u;
        const int which = pick(3);
        const uint32_t entry = g_lists[which].entry;
        R5900Context start{};
        begin(start, entry);
        setEnabled(pick(30) != 0u);
        for (const auto &u : used)
            std::memcpy(b.data() + u[0], a.data() + u[0], u[1] - u[0]);
        const auto run = [&](std::vector<uint8_t> &ram, R5900Context &c, PS2Runtime::RecompiledFunction first) {
            g_shots.clear();
            g_masked = false;
            first(ram.data(), &c, &runtime);
            while (c.pc == kWait) // what it waited for is there: back into the middle of the guest functions
            {
                ++g_waited;
                c.pc = g_waitingFor;
                mdlEffect_00348da0_0x348da0(ram.data(), &c, &runtime);
                if (c.pc == g_lists[which].after)
                    g_lists[which].guest(ram.data(), &c, &runtime);
            }
            if (c.pc != 0x123450u) std::printf("pc %X entry %X refuse %d waits %d\n", c.pc, entry, g_refuse, g_waits);
            CHECK(c.pc == 0x123450u);
            CHECK(!g_masked);
        };
        R5900Context x = start, y = start;
        g_drawCount = 0u;
        run(a, x, g_lists[which].guest);
        const auto expected = g_shots;
        g_drawCount = pick(7);
        run(b, y, slot(entry));
        shots += static_cast<unsigned>(expected.size());
        CHECK(g_shots.size() == expected.size());
        for (size_t i = 0; i < expected.size(); ++i)
        {
            if (std::memcmp(&g_shots[i], &expected[i], sizeof(Shot)))
                for (unsigned w = 0; w < sizeof(Shot) / 4; ++w)
                    if (reinterpret_cast<uint32_t *>(&g_shots[i])[w] != reinterpret_cast<const uint32_t *>(&expected[i])[w])
                        std::printf("draw %zu word %u: %08X native %08X\n", i, w, reinterpret_cast<const uint32_t *>(&expected[i])[w], reinterpret_cast<uint32_t *>(&g_shots[i])[w]);
            CHECK(std::memcmp(&g_shots[i], &expected[i], sizeof(Shot)) == 0);
        }
        for (int r = 16; r < 32; ++r)
            CHECK(std::memcmp(&x.r[r], &y.r[r], 16u) == 0);
        for (int r = 20; r < 32; ++r)
            CHECK(std::memcmp(&x.f[r], &y.f[r], 4u) == 0);
        // Left out on purpose: the packets and the place where the next one goes
        std::memset(b.data() + kPackets, 0, kPacketsEnd - kPackets);
        std::memset(a.data() + kPackets, 0, kPacketsEnd - kPackets);
        put(b.data(), kGp - 0x42FCu, word(a.data(), kGp - 0x42FCu));
        const uint32_t sp = getRegU32(&start, 29);
        const auto same = [&](uint32_t from, uint32_t to) {
            for (uint32_t i = from; i < to; i += 4u)
                if (word(a.data(), i) != word(b.data(), i) && (i < sp - 0x500u || i >= sp) && (i < 0x1F7F000u || i >= 0x1F80000u))
                {
                    std::printf("%X: %08X native %08X\n", i, word(a.data(), i), word(b.data(), i));
                    return false;
                }
            return true;
        };
        if (g_round % 1000 == 999)
            CHECK(same(0u, PS2_RAM_SIZE));
        for (const auto &u : used)
            CHECK(same(u[0], u[1]));
    }
    waits = g_waited;
    logCounters();
    setEnabled(true);
    g_refuse = 0;
    g_waits = false;
    g_quiet = true;
    scene(true);
    R5900Context start{};
    begin(start, 0x34ABC0u);
    const auto time = [&](PS2Runtime::RecompiledFunction fn) {
        const auto t = std::chrono::steady_clock::now();
        for (int i = 0; i < 20000; ++i)
        {
            R5900Context c = start;
            fn(a.data(), &c, &runtime);
        }
        return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t).count() / 20000.0;
    };
    const double old = time(g_lists[0].guest), now = time(slot(0x34ABC0u));
    std::printf("draws %u, waits %u; a list of 40 sprites: guest code %.2f us, native %.2f us (without the renderer)\nPASS\n", shots, waits, old, now);
}
