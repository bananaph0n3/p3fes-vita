// Differential test: 0x4D4350 native against the generated code on random packet lists, with transfers that finish at once.
// Build as p3fes_native_frames_test.cpp says.
#include "_rwDMAHandler_0x4d4350.cpp"
#include "_rwSkySetRenderState_0x4d6b90.cpp"
#include "../p3fes_native_packets.cpp"
#include <random>
#include <vector>
using namespace p3fes_native_packets;

#define SLOW(BITS, TYPE) \
    TYPE ps2SlowLoad##BITS(uint8_t *, R5900Context *, PS2Runtime *, uint32_t a) { return TYPE{}; } \
    void ps2SlowStore##BITS(uint8_t *, R5900Context *, PS2Runtime *, uint32_t, TYPE) { ++g_stores; }
unsigned g_stores;
SLOW(8, uint8_t)
SLOW(16, uint16_t)
SLOW(64, uint64_t)
SLOW(128, __m128i)
uint32_t ps2SlowLoad32(uint8_t *, R5900Context *, PS2Runtime *, uint32_t a) { return a == 0x10003020u ? 0x1F000002u : 0u; }
void ps2SlowStore32(uint8_t *, R5900Context *, PS2Runtime *, uint32_t, uint32_t) { ++g_stores; }
uint32_t PS2Runtime::Load32(uint8_t *, R5900Context *, uint32_t a) { return a == 0x10003020u ? 0x1F000002u : 0u; }
void PS2Runtime::Store32(uint8_t *, R5900Context *, uint32_t, uint32_t) { ++g_stores; }
bool PS2Runtime::eeCheckpointSlow(uint32_t) noexcept { return false; }
void PS2Runtime::handleBreak(uint8_t *, R5900Context *) { std::abort(); }
void librwcore_palquant_004d59d0_0x4d59d0(uint8_t *, R5900Context *c, PS2Runtime *) { SET_GPR_U32(c, 2, 1u); c->pc = GPR_U32(c, 31); }
void RpSkyTexCacheAccessSpeculate_0x4f0f30(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); } // state 1 is not under test
void RpSkyTexCacheAccessRaster_0x4f1020(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); }
const uint32_t g_ps2RecompiledFunctionTableBase = 0x4d0000, g_ps2RecompiledFunctionTableEnd = 0x4e0000;
const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0x10000 / 4;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[0x10000 / 4]{};
Fn &slot(uint32_t pc) { return g_ps2RecompiledFunctionTable[(pc - 0x4d0000) / 4]; }
bool PS2Runtime::hasFunction(uint32_t pc) const { return pc >= 0x4d0000 && pc < 0x4e0000 && slot(pc); }
PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t pc) { return hasFunction(pc) ? slot(pc) : nullptr; }
bool PS2Runtime::replaceFunction(uint32_t pc, RecompiledFunction fn) { slot(pc) = fn; return true; }
bool PS2Runtime::dispatchGuestBranch(uint8_t *ram, R5900Context *c, uint32_t target, uint32_t, uint32_t ret, GuestBranchKind, const char *)
{
    c->pc = target;
    lookupFunction(target)(ram, c, this);
    return c->pc == ret;
}
#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s (round %d)\n", __LINE__, #x, round); std::exit(1); } } while (0)

constexpr uint32_t kGp = 0x7d2cf0u, kLog = 0x30000u;
template <int N> void noted(uint8_t *ram, R5900Context *c, PS2Runtime *) // notes that it ran, and answers 0 now and then
{
    uint32_t n;
    std::memcpy(&n, ram + kLog, 4u);
    ram[kLog + 4u + n++] = N;
    std::memcpy(ram + kLog, &n, 4u);
    SET_GPR_U32(c, 2, N == 3 ? 0u : 1u);
    c->pc = GPR_U32(c, 31);
}

int main()
{
    int round = 0;
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    std::mt19937 rng(11);
    const auto pick = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    const auto store = [&](uint32_t at, uint32_t v) { std::memcpy(a.data() + at, &v, 4u); };
    slot(kHandler) = &_rwDMAHandler_0x4d4350;
    slot(0x4d1000) = &noted<1>;
    slot(0x4d1010) = &noted<2>;
    slot(0x4d1020) = &noted<3>;
    CHECK(install(runtime) && install(runtime));
    ps2x::gs::setPrimitiveRasterSuppressed(true);
    constexpr uint32_t kBack = 0x4d2000u, kCounters = 0x20000u, kList = 0x10000u;
    unsigned movies = 0u;
    for (round = 0; round < 3000; ++round)
    {
        std::memset(a.data() + kLog, 0, 0x1000u);
        for (uint32_t i = 0; i < 8u; ++i) store(kCounters + 4u * i, 1000u + pick(1000u));
        uint32_t at = kList;
        const uint32_t entries = pick(40u);
        for (uint32_t i = 0; i < entries; ++i)
        {
            const auto entry = [&](uint32_t tag, uint32_t value) { store(at, tag); store(at + 4u, value); at += 8u; };
            if (pick(400u) == 0u)
                entry(0x102u, kMoviePacket);
            switch (pick(9u))
            {
            case 0: entry(0x01u | pick(2u) * 0x1300u | pick(9u) << 12u, 0x100000u); break;
            case 1: entry(0x02u | pick(2u) * 0x100u | pick(9u) << 12u, 0x100000u); break;
            case 2: entry(0x1121u, 0x100000u); entry(0x122u, 0x110000u); break;
            case 3: entry(0x40u | pick(2u), 0x120000u + pick(4u) * 16u); break;
            case 4: case 5: entry(0x42u | pick(4u) << 12u, kCounters + 4u * pick(8u)); break;
            case 6: entry(0x4Fu, 0x4d1000u + 16u * pick(3u)); break;
            case 7: entry(pick(2u) ? 0x43u : 0x55u, 0u); break;
            case 8: { const uint32_t next = at + 8u + 16u * pick(4u); entry(0x7Fu, next); at = next; break; }
            }
        }
        store(kGp - kOwnGp, kGp);
        store(kGp - kNext, kList);
        store(kGp - kLast, at);
        a[kGp - kFlipDue] = pick(6u) == 0u;
        a[kGp - kUnderWay] = pick(6u) == 0u;
        a[kGp - kFlipsLeft] = static_cast<uint8_t>(pick(5u));
        b = a;
        // `hook`: the native side. The guest's transfers finish at once: the handler runs for each one that is under way.
        const auto run = [&](std::vector<uint8_t> &ram, bool hook) {
            Fn handler = hook ? slot(kHandler) : g_handler;
            const auto step = [&](uint32_t channel) {
                R5900Context c{};
                SET_GPR_U32((&c), 4, channel);
                SET_GPR_U32((&c), 28, channel == ~0u ? kGp : 0x123450u);
                SET_GPR_U32((&c), 29, 0x1f00000u);
                SET_GPR_U32((&c), 31, kBack);
                for (int i = 16; i < 24; ++i) SET_GPR_U32((&c), i, 77u + i);
                // The interrupt's $gp is another program's in reality: 0x4378 below it still holds RenderWare's.
                store(0x123450u - kOwnGp, kGp);
                std::memcpy(ram.data() + 0x123450u - kOwnGp, a.data() + 0x123450u - kOwnGp, 4u);
                c.cop0_status = 0u;
                c.pc = kHandler;
                handler(ram.data(), &c, &runtime);
                CHECK(c.pc == kBack && GPR_U32((&c), 28) == (channel == ~0u ? kGp : 0x123450u) && GPR_U32((&c), 29) == 0x1f00000u);
                CHECK(GPR_S32((&c), 2) == -1 && (c.cop0_status != 0u) == (channel != ~0u));
                for (int i = 16; i < 24; ++i) CHECK(GPR_U32((&c), i) == 77u + i);
            };
            step(~0u);
            for (int k = 0; k < 400; ++k)
            {
                if (ram[kGp - kUnderWay] != 0u)
                    step(1u + (k & 1));
                else if (ram[kGp - kFlipDue] != 0u && k % 3 == 0) // the vertical blank takes the flip
                {
                    ram[kGp - kFlipDue] = 0u;
                    ram[kLog + 0x800u] = ram[kLog + 0x800u] * 5u + ram[kGp - kFlipHalf] + 1u;
                    step(~0u);
                }
            }
        };
        run(a, false);
        const unsigned stores = g_stores;
        g_needed = 0u;
        run(b, true);
        movies += g_stores != stores; // sent as before
        CHECK((g_stores != stores) == (g_needed != 0u) || g_needed == 0u);
        for (uint32_t i = 0x10000u; i < 0x31000u; ++i) CHECK(a[i] == b[i]);
        for (uint32_t i = kGp - 0x4400u; i < kGp - 0x4300u; ++i) CHECK(a[i] == b[i]);
        uint32_t next;
        std::memcpy(&next, b.data() + kGp - kNext, 4u);
        CHECK(next == at);
    }
    CHECK(movies > 20u && movies < 600u && g_guestCalls > 0u && g_left > 10000u && g_flips > 3000u && g_callbacks > 3000u);

    // Render states. The packet goes to 0x40000; everything else around $gp must end up the same.
    slot(0x4d59d0) = &librwcore_palquant_004d59d0_0x4d59d0;
    static constexpr uint32_t states[]{2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 20, 29, 30, 40};
    static constexpr uint32_t filter[]{0x4D7178, 0x4D718C, 0x4D71A4, 0x4D71BC, 0x4D71D4, 0x4D71EC, 0x4D724C};
    static constexpr uint32_t from[]{0x4D727C, 0x4D7288, 0x4D7294, 0x4D72A0, 0x4D72AC, 0x4D72B8, 0x4D7368};
    static constexpr uint32_t to[]{0x4D7398, 0x4D73A4, 0x4D73B0, 0x4D73BC, 0x4D73C8, 0x4D73D4, 0x4D7484};
    static constexpr uint32_t compare[]{0x4D75FC, 0x4D7614, 0x4D762C, 0x4D7644, 0x4D765C, 0x4D7674, 0x4D768C, 0x4D76A4, 0x4D7720};
    unsigned ones = 0u, zeros = 0u;
    for (round = 0; round < 400000; ++round)
    {
        if (round % 50 == 0)
        {
            for (uint32_t i = kGp - 0x5000u; i < kGp - 0x4100u; i += 4u) store(i, rng());
            for (uint32_t i = 0; i < 7u; ++i) store(0x7BCCC0u + 4u * i, filter[pick(7u)]);
            for (uint32_t i = 0; i < 9u; ++i) store(0x7BCC90u + 4u * i, from[pick(7u)]);
            for (uint32_t i = 0; i < 9u; ++i) store(0x7BCC60u + 4u * i, to[pick(7u)]);
            for (uint32_t i = 0; i < 9u; ++i) store(0x7BCC30u + 4u * i, compare[pick(9u)]);
            for (uint32_t i = 0; i < 36u; ++i) store(0x77EF80u + 4u * i, pick(5u) == 0u ? rng() : pick(256u));
            store(kGp - 0x4F28u, pick(6u));
            store(kGp - 0x4F24u, pick(6u));
        }
        store(kGp - 0x42FCu, 0x40000u);
        const uint32_t state = states[pick(std::size(states))], kind = pick(4u);
        const uint32_t value = state == 30u ? pick(256u) : kind == 0u ? rng() : kind == 1u ? 0u : pick(10u);
        std::memcpy(b.data() + 0x77E000u, a.data() + 0x77E000u, kGp - 0x77E000u);
        R5900Context c{};
        SET_GPR_U32((&c), 4, state);
        SET_GPR_S32((&c), 5, value);
        SET_GPR_U32((&c), 28, kGp);
        SET_GPR_U32((&c), 29, 0x1f00000u);
        SET_GPR_U32((&c), 31, kBack);
        c.pc = 0x4d6b90u;
        _rwSkySetRenderState_0x4d6b90(a.data(), &c, &runtime);
        CHECK(c.pc == kBack);
        int result = -1;
        CHECK(renderState(b.data(), state, value, result));
        CHECK(static_cast<uint32_t>(result) == GPR_U32((&c), 2));
        ++(result ? ones : zeros);
        for (uint32_t i = kGp - 0x5000u; i < kGp - 0x4100u; i += 4u)
            if (i != kGp - 0x42FCu && std::memcmp(a.data() + i, b.data() + i, 4u) != 0)
            {
                std::printf("FAILED state %u value %X: gp-%X\n", state, value, kGp - i);
                return 1;
            }
    }
    CHECK(ones > 100000u && zeros > 50000u);
    logCounters();
    std::puts("PASS");
}
