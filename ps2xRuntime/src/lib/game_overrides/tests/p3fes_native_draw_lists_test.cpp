// Host test against the generated code. Build as p3fes_native_frames_test.cpp says.
#include "../p3fes_native_draw_lists.cpp"
#include "k_clump_001a7b50_0x1a7b50.cpp"
#include "k_clump_001a7fc0_0x1a7fc0.cpp"
#include "k_clump_001a8140_0x1a8140.cpp"
#include <algorithm>
#include <map>
#include <random>
#include <vector>

const uint32_t g_ps2RecompiledFunctionTableBase = 0x100000;
const uint32_t g_ps2RecompiledFunctionTableEnd = 0x540000;
const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0x440000 / 4;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[g_ps2RecompiledFunctionTableSlotCount]{};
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
bool PS2Runtime::hasFunction(uint32_t pc) const { return pc >= 0x100000 && pc < 0x540000 && g_ps2RecompiledFunctionTable[(pc - 0x100000) / 4]; }
PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t pc) { return hasFunction(pc) ? g_ps2RecompiledFunctionTable[(pc - 0x100000) / 4] : nullptr; }
bool PS2Runtime::replaceFunction(uint32_t pc, RecompiledFunction fn) { g_ps2RecompiledFunctionTable[(pc - 0x100000) / 4] = fn; return true; }
bool PS2Runtime::dispatchGuestBranch(uint8_t *ram, R5900Context *c, uint32_t target, uint32_t, uint32_t ret, GuestBranchKind, const char *)
{
    c->pc = target;
    lookupFunction(target)(ram, c, this);
    return c->pc == ret;
}
#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

// What the lists ask for stands in the parts themselves. A draw writes down which states were set when it came.
std::map<uint32_t, uint32_t> g_states;
std::vector<std::pair<uint32_t, std::map<uint32_t, uint32_t>>> g_log;
bool g_nativeAnswers = true, g_waits = false;
uint32_t g_waitingFor = 0u;
unsigned g_setCalls = 0u, g_waited = 0u;
void back(R5900Context *c, uint32_t v0) { SET_GPR_U32(c, 2, v0); c->pc = getRegU32(c, 31); }
void trash(R5900Context *c) { for (int r : {3, 4, 5, 6, 7, 8}) SET_GPR_U32(c, r, 0xDEAD0000u + r); }
uint32_t at(const uint8_t *ram, uint32_t a) { uint32_t v; std::memcpy(&v, ram + a, 4u); return v; }
constexpr uint32_t kSeenAt = 0x60u, kOpaqueAt = 0x30u; // of an atomic and of a geometry

void RpAtomicGetWorldBoundingSphere_0x4912b0(uint8_t *, R5900Context *c, PS2Runtime *) { const uint32_t a = getRegU32(c, 4); trash(c); back(c, a + 0x2Cu); }
void RwCameraFrustumTestSphere_0x4c9df0(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    CHECK(getRegU32(c, 4) == at(ram, 0x960070u));
    const uint32_t v = at(ram, getRegU32(c, 5) - 0x2Cu + kSeenAt);
    trash(c);
    back(c, v);
}
void RpSkyRenderStateSet_0x4d7f60(uint8_t *, R5900Context *c, PS2Runtime *) { g_states[100u + getRegU32(c, 4)] = getRegU32(c, 5); ++g_setCalls; trash(c); back(c, 1u); }
void k_clump_001a7910_0x1a7910(uint8_t *ram, R5900Context *c, PS2Runtime *) { ram[getRegU32(c, 4) + 0x70u] += ram[getRegU32(c, 5) + 1u] + 1u; trash(c); back(c, 0u); }
void RpGeometryForAllMaterials_0x4932c0(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    CHECK(getRegU32(c, 5) == 0x1A74B0u);
    const uint32_t g = getRegU32(c, 4), v = 1u;
    if (at(ram, g + kOpaqueAt))
        std::memcpy(ram + getRegU32(c, 6), &v, 4u);
    trash(c);
    back(c, g);
}
void k_fldFrame_001a8920_0x1a8920(uint8_t *, R5900Context *c, PS2Runtime *) { g_log.push_back({getRegU32(c, 5), {{0u, getRegU32(c, 4)}}}); trash(c); back(c, 0u); }
void setState(uint8_t *, R5900Context *c, PS2Runtime *) { g_states[getRegU32(c, 4)] = getRegU32(c, 5); ++g_setCalls; trash(c); back(c, 1u); }
void drawPart(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    const uint32_t atomic = getRegU32(c, 4);
    g_log.push_back({atomic, g_states});
    trash(c);
    if (g_waits && at(ram, atomic + 0x64u)) // the guest function has to wait: the caller is left and goes on later
    {
        g_waitingFor = getRegU32(c, 31);
        c->pc = 0x200000u;
        return;
    }
    back(c, atomic);
}
namespace p3fes_native_visibility
{
int seen(uint8_t *ram, uint32_t, uint32_t atomic) { return g_nativeAnswers || atomic % 32u == 0u ? static_cast<int>(at(ram, atomic + kSeenAt)) : -1; }
}
namespace p3fes_native_frame_cuts
{
bool setStateNow(uint8_t *, uint32_t state, uint32_t value) { if (g_nativeAnswers) g_states[state] = value, ++g_setCalls; return g_nativeAnswers; }
bool setSkyStateNow(uint8_t *, uint32_t state, uint32_t value) { if (g_nativeAnswers) g_states[100u + state] = value, ++g_setCalls; return g_nativeAnswers; }
}
namespace p3fes_native_user_data
{
bool fadeColours(uint8_t *ram, R5900Context *c) { if (!g_nativeAnswers) return false; ram[getRegU32(c, 4) + 0x70u] += ram[getRegU32(c, 5) + 1u] + 1u; return true; }
int anyOpaque(const uint8_t *ram, uint32_t geometry) { return g_nativeAnswers ? at(ram, geometry + kOpaqueAt) != 0u : -1; }
}

int main()
{
    using namespace p3fes_native_draw_lists;
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    const auto slot = [](uint32_t pc) -> PS2Runtime::RecompiledFunction & { return g_ps2RecompiledFunctionTable[(pc - 0x100000) / 4]; };
    constexpr uint32_t kSetter = 0x300000u, kDraw = 0x300010u;
    slot(kSolid) = &k_clump_001a7b50_0x1a7b50;
    slot(kMiddle) = &k_clump_001a7fc0_0x1a7fc0;
    slot(kClear) = &k_clump_001a8140_0x1a8140;
    slot(kSphere) = &RpAtomicGetWorldBoundingSphere_0x4912b0;
    slot(kFrustum) = &RwCameraFrustumTestSphere_0x4c9df0;
    slot(kSkyState) = &RpSkyRenderStateSet_0x4d7f60;
    slot(kFade) = &k_clump_001a7910_0x1a7910;
    slot(kForAllMaterials) = &RpGeometryForAllMaterials_0x4932c0;
    slot(kPutOff) = &k_fldFrame_001a8920_0x1a8920;
    slot(kSetter) = &setState;
    slot(kDraw) = &drawPart;
    CHECK(install(runtime));
    std::mt19937 rng(11);
    const auto pick = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    const auto put32 = [&](uint32_t address, uint32_t v) { std::memcpy(a.data() + address, &v, 4u); };
    unsigned guestSets = 0u, nativeSets = 0u, draws = 0u;
    for (int round = 0; round < 9000; ++round)
    {
        put32(0x960070u, 0xC36450u);
        put32(0x960090u, kSetter);
        for (uint32_t gate : {0x6B0Cu, 0x6AFCu, 0x6AF8u, 0x6B08u, 0x6B04u, 0x6B00u, 0x6AF4u, 0x6AECu, 0x6AF0u, 0x4B98u})
            put32(kGp - gate, pick(6) ? 1u : 0u);
        constexpr uint32_t list = 0x500000u, stackTop = 0x1F00000u;
        uint32_t next = 0x510000u;
        const auto take = [&](uint32_t size) { const uint32_t r = next; next += size + 4u * pick(4); return r; };
        for (uint32_t offset : {0x8u, 0xCu, 0x10u, 0x14u, 0x18u, 0x1Cu, 0x20u, 0x24u, 0x28u})
        {
            uint32_t link = list + offset;
            for (uint32_t n = pick(3) ? 0u : pick(5); n != 0u; --n)
            {
                const uint32_t part = take(0x30u), atomic = take(0x80u), geometry = pick(8) ? take(0x40u) : 0u;
                put32(link, part);
                link = part + 0x28u;
                put32(part, atomic);
                put32(part + 4u, pick(3) ? pick(3) : 1u);
                put32(part + 8u, pick(3));
                put32(part + 0xCu, rng());
                const float solid = std::array<float, 6>{0.0f, 1.0f, 0.5f, 0.99f, 2.0f, -1.0f}[pick(6)];
                std::memcpy(a.data() + part + 0x18u, &solid, 4u);
                put32(atomic + 0x18u, geometry);
                put32(atomic + 0x48u, kDraw);
                put32(atomic + kSeenAt, pick(3));
                put32(atomic + 0x64u, pick(12) == 0u);
                if (geometry)
                    put32(geometry + kOpaqueAt, pick(2));
            }
            put32(link, 0u);
        }
        g_nativeAnswers = pick(3) != 0u;
        g_waits = pick(3) == 0u;
        const uint32_t entry = std::array<uint32_t, 3>{kSolid, kMiddle, kClear}[pick(3)];
        R5900Context start{};
        for (int r = 1; r < 32; ++r)
            start.r[r] = _mm_set_epi32(rng(), rng(), rng(), rng());
        SET_GPR_U32(&start, 28, kGp);
        SET_GPR_U32(&start, 29, stackTop - 16u * pick(8));
        SET_GPR_U32(&start, 31, 0x123450u);
        SET_GPR_U32(&start, 4, pick(50) ? list : 0u);
        SET_GPR_U32(&start, 5, pick(4) ? 1u : 0u);
        start.pc = entry;
        const std::map<uint32_t, uint32_t> states{{6u, pick(2)}, {8u, pick(2)}, {14u, pick(2)}, {102u, pick(9)}, {103u, pick(9)}};
        b = a;
        const auto run = [&](std::vector<uint8_t> &ram, R5900Context &c, PS2Runtime::RecompiledFunction first, PS2Runtime::RecompiledFunction guest) {
            g_states = states;
            g_log.clear();
            g_setCalls = 0u;
            first(ram.data(), &c, &runtime);
            while (c.pc == 0x200000u) // what it waited for is there: back into the middle of the guest function
            {
                ++g_waited;
                c.pc = g_waitingFor;
                guest(ram.data(), &c, &runtime);
            }
            CHECK(c.pc == 0x123450u);
        };
        R5900Context x = start, y = start;
        const auto guest = entry == kSolid ? g_solid : entry == kMiddle ? g_middle : g_clear;
        run(a, x, guest, guest);
        const auto log = g_log;
        const auto last = g_states;
        guestSets += g_setCalls;
        run(b, y, entry == kSolid ? &solidHook : entry == kMiddle ? &middleHook : &clearHook, guest);
        nativeSets += g_setCalls;
        draws += static_cast<unsigned>(log.size());
        CHECK(g_log == log);
        CHECK(g_states == last);
        for (int r = 16; r < 32; ++r)
            CHECK(std::memcmp(&x.r[r], &y.r[r], 16u) == 0);
        const uint32_t sp = getRegU32(&start, 29);
        CHECK(std::memcmp(a.data(), b.data(), sp - 0x200u) == 0 && std::memcmp(a.data() + sp, b.data() + sp, PS2_RAM_SIZE - sp) == 0);
    }
    logCounters();
    std::printf("draws %u, waits %u, states set %u by the guest, %u native\nPASS\n", draws, g_waited, guestSets, nativeSets);
}
