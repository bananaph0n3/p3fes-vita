// Host test against the generated code. Build as p3fes_native_frames_test.cpp says.
#include "../p3fes_native_characters.cpp"
#include "mdl00317730_0x317730.cpp"
#include "mdlManager_00317a20_0x317a20.cpp"
#include "mdlManager_00313490_0x313490.cpp"
#include "mdlManager_00318d10_0x318d10.cpp"
#include "mdlManager_003197c0_0x3197c0.cpp"
#include "mdlLookAtIsActive_0x3191d0.cpp"
#include "mdlLookAtSetTargetScale_0x319210.cpp"
#include "mdlAnim003185b0_0x3185b0.cpp"
#include "mdlManager_00319770_0x319770.cpp"
#include "mdlGetMatrix_0x318b60.cpp"
#include "mdlAnimSetSpeed_0x3189f0.cpp"
#include "mdlSetColor_0x318ad0.cpp"
#include "RwFrameForAllChildren_0x4cb6e0.cpp"
#include "mdlManager_00315010_0x315010.cpp"
#include "librphanim_rphanim_00466720_0x466720.cpp"
#include "RwFrameGetLTM_0x4cb2f0.cpp"
#include "RwMatrixMultiply_0x4c2f30.cpp"
#include "mdlFile_0031f5c0_0x31f5c0.cpp"
#include "mdlManager_00313ca0_0x313ca0.cpp"
#include "mdlManager_00314d30_0x314d30.cpp"
#include "RpClumpForAllAtomics_0x4916d0.cpp"
#include <chrono>
#include <map>
#include <random>
#include <vector>

using namespace p3fes_native_characters;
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

// The functions around write down how they were called, and some change what the callers look at again.
int g_round = 0;
constexpr uint32_t kWait = 0x200000u, kSetter = 0x300000u;
std::vector<uint32_t> g_log;
std::map<uint32_t, PS2Runtime::RecompiledFunction> g_code; // generated code by address, to go on after a wait
bool g_waits = false, g_nativeStates = true, g_quiet = false;
uint32_t g_waitingFor = 0u, g_waited = 0u, g_count = 0u;
void back(R5900Context *c, uint32_t v0)
{
    for (int r : {3, 4, 5, 6, 7, 8, 9, 10})
        SET_GPR_U32(c, r, 0xDEAD0000u + r);
    for (int f = 0; f < 20; ++f)
        c->f[f] = 77.0f;
    SET_GPR_U32(c, 2, v0);
    if (g_waits && ++g_count % 17u == 0u)
    {
        g_waitingFor = getRegU32(c, 31);
        c->pc = kWait;
        return;
    }
    c->pc = getRegU32(c, 31);
}
void note(R5900Context *c, uint32_t who, int words, int reals)
{
    if (g_quiet)
        return;
    g_log.push_back(who);
    for (int i = 0; i < words; ++i)
        g_log.push_back(getRegU32(c, 4 + i));
    for (int i = 0; i < reals; ++i)
        g_log.push_back(ps2FloatBits(c->f[12 + i]));
}
#define STUB(SYMBOL, ADDRESS, WORDS, REALS) void SYMBOL(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, ADDRESS, WORDS, REALS); back(c, 0u); }
STUB(librphanim_rphanim_00466ef0_0x466ef0, 0x466ef0u, 1, 0)
STUB(librtanim_rtanim_004b6ec0_0x4b6ec0, 0x4b6ec0u, 2, 0)
STUB(librtanim_rtanim_004b7510_0x4b7510, 0x4b7510u, 3, 1)
STUB(mdlFile_0031d9c0_0x31d9c0, 0x31d9c0u, 2, 0)
STUB(mdlFile_0031dc80_0x31dc80, 0x31dc80u, 2, 0)
STUB(mdlFile_0031dda0_0x31dda0, 0x31dda0u, 2, 0)
STUB(mdlFile_0031e1e0_0x31e1e0, 0x31e1e0u, 1, 0)
STUB(mdlFile_00320640_0x320640, 0x320640u, 1, 2)
STUB(mdlManager_00311480_0x311480, 0x311480u, 2, 0)
STUB(mdlManager_00311640_0x311640, 0x311640u, 3, 1)
STUB(mdlManager_00312d40_0x312d40, 0x312d40u, 2, 0)
STUB(mdlManager_003151d0_0x3151d0, 0x3151d0u, 1, 0)
STUB(mdlManager_00315c20_0x315c20, 0x315c20u, 1, 0)
STUB(mdlManager_00311730_0x311730, 0x311730u, 4, 0)
STUB(mdlEffect_00321fe0_0x321fe0, 0x321fe0u, 0, 0)
STUB(RpSkyRenderStateSet_0x4d7f60, 0x4d7f60u, 2, 0)
STUB(k_clump_001a7b50_0x1a7b50, 0x1a7b50u, 2, 0)
STUB(k_clump_001a7fc0_0x1a7fc0, 0x1a7fc0u, 2, 0)
STUB(k_clump_001a8140_0x1a8140, 0x1a8140u, 2, 0)
STUB(h_snd_0010a240_0x10a240, 0x10a240u, 3, 0)
STUB(h_snd_0010a4e0_0x10a4e0, 0x10a4e0u, 4, 0)
STUB(h_snd_0010a0e0_0x10a0e0, 0x10a0e0u, 2, 0)
STUB(mdlFile_003204a0_0x3204a0, 0x3204a0u, 2, 3)
STUB(mdlFile_00320770_0x320770, 0x320770u, 1, 0)
STUB(mdlFile_00320380_0x320380, 0x320380u, 1, 1)
STUB(mdlFile_00320810_0x320810, 0x320810u, 1, 0)
STUB(mdlManager_00313090_0x313090, 0x313090u, 2, 0)
STUB(librwcore_balist_004c21d0_0x4c21d0, 0x4c21d0u, 1, 0)
STUB(_rwSListGetEnd_0x4c21e0, 0x4c21e0u, 1, 0)
STUB(RpMatFXMaterialGetEffects_0x469030, 0x469030u, 1, 0)
STUB(librtanim_rtanim_004b97b0_0x4b97b0, 0x4b97b0u, 2, 0)
STUB(librtanim_rtanim_004b7010_0x4b7010, 0x4b7010u, 3, 0)
STUB(librtanim_rtanim_004b74c0_0x4b74c0, 0x4b74c0u, 1, 1)
STUB(librtanim_rtanim_004b9370_0x4b9370, 0x4b9370u, 1, 0)
void mdlFile_0031ebe0_0x31ebe0(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    const uint32_t file = word(ram, getRegU32(c, 4));
    if (file == 0u || (half(ram, file + 0xEu) & 1u) != 0u) // it is there: the function only says so
    {
        SET_GPR_U32(c, 2, 1u);
        c->pc = getRegU32(c, 31);
        return;
    }
    note(c, 0x31ebe0u, 1, 0);
    back(c, 0u);
}
STUB(mdlFile_0031e240_0x31e240, 0x31e240u, 2, 0)
STUB(mdlFile_0031dd40_0x31dd40, 0x31dd40u, 2, 0)
STUB(k_clump_001a69a0_0x1a69a0, 0x1a69a0u, 3, 0)
STUB(k_clump_001a88e0_0x1a88e0, 0x1a88e0u, 1, 0)
void librtanim_rtanim_004b7240_0x4b7240(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    note(c, 0x4b7240u, 1, 1);
    const uint32_t moving = getRegU32(c, 4), slot = word(ram, moving + 8u);
    put(ram, moving + 4u, real(ram, moving + 4u) + c->f[12]);
    // the game's own code, called at a point of the movement
    if (const uint32_t change = word(ram, moving + 12u); change == 1u)
        putHalf(ram, slot, half(ram, slot) ^ 0x12u);
    else if (change == 2u)
        put(ram, slot + 0x2Cu, 0u);
    back(c, 1u);
}
void librwcore_baframe_004cb7f0_0x4cb7f0(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    note(c, 0x4cb7f0u, 3, 0);
    const uint32_t frame = getRegU32(c, 4);
    std::memcpy(ram + frame + 0x10u, ram + getRegU32(c, 5), 64u);
    ram[word(ram, frame + 0xA0u) + 3u] |= 3u;
    back(c, frame);
}
void librwcore_basync_004cf4c0_0x4cf4c0(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    note(c, 0x4cf4c0u, 1, 0);
    const uint32_t root = getRegU32(c, 4);
    ram[root + 3u] &= 0xFAu;
    std::memcpy(ram + root + 0x50u, ram + root + 0x10u, 64u);
    back(c, 0u);
}
void mdlStreamRead_0x316f70(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    const uint32_t model = getRegU32(c, 4);
    if ((half(ram, model + 0xD8u) & 0x1000u) == 0u) // the native code does not ask for a model that is there
        note(c, 0x316f70u, 1, 0);
    if (half(ram, model + 0xD8u) & 0x1000u)
    {
        SET_GPR_U32(c, 2, 1u);
        c->pc = getRegU32(c, 31);
        return;
    }
    const bool now = word(ram, model + 0x420u) != 0u;
    if (now)
        putHalf(ram, model + 0xD8u, half(ram, model + 0xD8u) | 0x1000u);
    back(c, now);
}
void tint(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    note(c, 0x315f50u, 1, 0);
    const uint32_t atomic = getRegU32(c, 4), order = getRegU32(c, 5);
    if (!g_quiet)
        g_log.push_back(word(ram, order)), g_log.push_back(half(ram, order + 4u));
    back(c, atomic);
}
void seeThrough(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    note(c, 0x316360u, 1, 0);
    const uint32_t atomic = getRegU32(c, 4);
    if (word(ram, atomic + 0x20u))
        put(ram, getRegU32(c, 5), 0u);
    back(c, word(ram, atomic + 0x20u) ? 0u : atomic);
}
void setState(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, 1u, 2, 0); back(c, 1u); }
namespace p3fes_native_frame_cuts
{
bool setStateNow(uint8_t *, uint32_t state, uint32_t value)
{
    if (g_nativeStates && !g_quiet)
        g_log.insert(g_log.end(), {1u, state, value});
    return g_nativeStates;
}
}

int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    const auto slot = [](uint32_t pc) -> PS2Runtime::RecompiledFunction & { return g_ps2RecompiledFunctionTable[(pc - 0x100000) / 4]; };
    g_code = {
        {0x317730u, &mdl00317730_0x317730},
        {0x317a20u, &mdlManager_00317a20_0x317a20},
        {0x313490u, &mdlManager_00313490_0x313490},
        {0x318d10u, &mdlManager_00318d10_0x318d10},
        {0x3197c0u, &mdlManager_003197c0_0x3197c0},
        {0x3191d0u, &mdlLookAtIsActive_0x3191d0},
        {0x319210u, &mdlLookAtSetTargetScale_0x319210},
        {0x3185b0u, &mdlAnim003185b0_0x3185b0},
        {0x319770u, &mdlManager_00319770_0x319770},
        {0x318b60u, &mdlGetMatrix_0x318b60},
        {0x3189f0u, &mdlAnimSetSpeed_0x3189f0},
        {0x318ad0u, &mdlSetColor_0x318ad0},
        {0x4cb6e0u, &RwFrameForAllChildren_0x4cb6e0},
        {0x315010u, &mdlManager_00315010_0x315010},
        {0x466720u, &librphanim_rphanim_00466720_0x466720},
        {0x4cb2f0u, &RwFrameGetLTM_0x4cb2f0},
        {0x4c2f30u, &RwMatrixMultiply_0x4c2f30},
        {0x31f5c0u, &mdlFile_0031f5c0_0x31f5c0},
        {0x313ca0u, &mdlManager_00313ca0_0x313ca0},
        {0x314d30u, &mdlManager_00314d30_0x314d30},
        {0x4916d0u, &RpClumpForAllAtomics_0x4916d0},
    };
    for (const auto &[address, code] : g_code)
        slot(address) = code;
    slot(0x466ef0u) = &librphanim_rphanim_00466ef0_0x466ef0;
    slot(0x4b6ec0u) = &librtanim_rtanim_004b6ec0_0x4b6ec0;
    slot(0x4b7510u) = &librtanim_rtanim_004b7510_0x4b7510;
    slot(0x31d9c0u) = &mdlFile_0031d9c0_0x31d9c0;
    slot(0x31dc80u) = &mdlFile_0031dc80_0x31dc80;
    slot(0x31dda0u) = &mdlFile_0031dda0_0x31dda0;
    slot(0x31e1e0u) = &mdlFile_0031e1e0_0x31e1e0;
    slot(0x320640u) = &mdlFile_00320640_0x320640;
    slot(0x311480u) = &mdlManager_00311480_0x311480;
    slot(0x311640u) = &mdlManager_00311640_0x311640;
    slot(0x312d40u) = &mdlManager_00312d40_0x312d40;
    slot(0x3151d0u) = &mdlManager_003151d0_0x3151d0;
    slot(0x315c20u) = &mdlManager_00315c20_0x315c20;
    slot(0x311730u) = &mdlManager_00311730_0x311730;
    slot(0x321fe0u) = &mdlEffect_00321fe0_0x321fe0;
    slot(0x4d7f60u) = &RpSkyRenderStateSet_0x4d7f60;
    slot(0x1a7b50u) = &k_clump_001a7b50_0x1a7b50;
    slot(0x1a7fc0u) = &k_clump_001a7fc0_0x1a7fc0;
    slot(0x1a8140u) = &k_clump_001a8140_0x1a8140;
    slot(0x1a88e0u) = &k_clump_001a88e0_0x1a88e0;
    slot(0x4b7240u) = &librtanim_rtanim_004b7240_0x4b7240;
    slot(0x4cb7f0u) = &librwcore_baframe_004cb7f0_0x4cb7f0;
    slot(0x4cf4c0u) = &librwcore_basync_004cf4c0_0x4cf4c0;
    slot(0x316f70u) = &mdlStreamRead_0x316f70;
    slot(0x10a240u) = &h_snd_0010a240_0x10a240;
    slot(0x10a4e0u) = &h_snd_0010a4e0_0x10a4e0;
    slot(0x10a0e0u) = &h_snd_0010a0e0_0x10a0e0;
    slot(0x3204a0u) = &mdlFile_003204a0_0x3204a0;
    slot(0x320770u) = &mdlFile_00320770_0x320770;
    slot(0x320380u) = &mdlFile_00320380_0x320380;
    slot(0x320810u) = &mdlFile_00320810_0x320810;
    slot(0x313090u) = &mdlManager_00313090_0x313090;
    slot(0x4c21d0u) = &librwcore_balist_004c21d0_0x4c21d0;
    slot(0x4c21e0u) = &_rwSListGetEnd_0x4c21e0;
    slot(0x469030u) = &RpMatFXMaterialGetEffects_0x469030;
    slot(0x4b97b0u) = &librtanim_rtanim_004b97b0_0x4b97b0;
    slot(0x4b7010u) = &librtanim_rtanim_004b7010_0x4b7010;
    slot(0x4b74c0u) = &librtanim_rtanim_004b74c0_0x4b74c0;
    slot(0x4b9370u) = &librtanim_rtanim_004b9370_0x4b9370;
    slot(0x31EBE0u) = &mdlFile_0031ebe0_0x31ebe0;
    slot(0x31E240u) = &mdlFile_0031e240_0x31e240;
    slot(0x31DD40u) = &mdlFile_0031dd40_0x31dd40;
    slot(0x1A69A0u) = &k_clump_001a69a0_0x1a69a0; // finds a bone by its name
    slot(0x315F50u) = &tint;
    slot(0x316360u) = &seeThrough;
    slot(kSetter) = &setState;
    CHECK(install(runtime));
    const auto natives = [&](bool on) {
        slot(kUpdate) = on ? &updateHook : g_update;
        slot(kDraw) = on ? &drawHook : g_drawing;
    };
    std::mt19937 rng(3);
    const auto pick = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
    const auto between = [&](float a, float b) { return a + (b - a) * static_cast<float>(rng() % 100000u) / 100000.0f; };
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    const auto put32 = [&](uint32_t address, uint32_t v) { put(a.data(), address, v); };
    constexpr uint32_t start = 0x500000u, stackTop = 0x1F00000u;
    uint32_t next = start;
    bool plain = false;
    const auto take = [&](uint32_t size) { const uint32_t r = next; next += (size + 15u) & ~15u; std::memset(a.data() + r, 0, size); return r; };
    const auto rare = [&](uint32_t n) { return !plain && pick(n) == 0u; };
    const auto matrix = [&](uint32_t at) {
        for (uint32_t i = 0; i < 16u; ++i)
            put(a.data(), at + 4u * i, between(-2.0f, 2.0f));
        put32(at + 12u, rng());
    };
    const auto movements = [&](uint32_t count) {
        const uint32_t set = take(8u), data = take(0x50u * count + 0x44u);
        put32(set, data);
        putHalf(a.data(), set + 4u, count);
        for (uint32_t i = 0; i < count; ++i)
            put32(data + 0x40u + 0x50u * i, rare(5) ? 0u : rare(5) ? kNoMovement : 0x4000000u + i);
        return set;
    };
    const auto model = [&](const auto &self, uint32_t depth) -> uint32_t {
        const uint32_t m = take(0x430u);
        matrix(m);
        matrix(m + 0x40u);
        for (uint32_t i = 0; i < 3u; ++i)
            put(a.data(), m + 0x80u + 4u * i, between(0.5f, 2.0f));
        put32(m + 0xD0u, rng());
        if (plain)
            a[m + 0xD3u] = 0xFFu;
        else if (pick(4) == 0u)
            a[m + 0xD3u] = pick(2) ? 0u : 0xFFu;
        putHalf(a.data(), m + 0xD4u, rare(4) ? 5u : 1u);
        uint32_t flags = plain ? 0x1018u : (rng() & 0x7F8u) | (pick(12) ? 0x1000u : 0u) | (rare(4) ? 1u : 0u) | (rare(8) ? 2u : 0u) | (rare(5) ? 4u : 0u) | (rare(9) ? 0x8000u : 0u);
        putHalf(a.data(), m + 0xD8u, flags);
        // the bones, as frames with ids
        const uint32_t clump = take(0x40u), bones = plain ? 40u : 1u + pick(24);
        std::vector<uint32_t> frames;
        for (uint32_t i = 0; i < bones; ++i)
        {
            const uint32_t f = take(0xB0u);
            matrix(f + 0x10u);
            matrix(f + 0x50u);
            put32(f + 0xA4u, rare(10) ? 3u : i);
            put32(f + 0xA0u, frames.empty() ? f : frames[0]);
            if (!frames.empty())
            {
                const uint32_t parent = frames[pick(static_cast<uint32_t>(frames.size()))];
                put32(f + 4u, parent);
                put32(f + 0x9Cu, word(a.data(), parent + 0x98u));
                put32(parent + 0x98u, f);
            }
            frames.push_back(f);
        }
        put32(m + 0xDCu, clump);
        put32(clump + 4u, frames[0]);
        uint32_t link = clump + 8u;
        for (uint32_t i = pick(4); i != 0u; --i)
        {
            const uint32_t atomic = take(0x60u);
            put32(atomic + 0x20u, pick(4) != 0u);
            put32(link, atomic + 0x40u);
            link = atomic + 0x40u;
        }
        put32(link, clump + 8u);
        put32(m + 0xE0u, rare(5) ? 0u : 0x4100000u);
        put32(m + 0xE4u, rng());
        put32(m + 0xE8u, rng());
        for (uint32_t i = 0; i < 4u; ++i)
        {
            const uint32_t s = m + 0xECu + 0x9Cu * i, bonesOf = take(0x24u), moving = take(0x20u);
            put32(bonesOf + 0x20u, moving);
            put(a.data(), moving + 4u, between(0.0f, 9.0f));
            put32(moving + 8u, s);
            put32(moving + 12u, rare(12) ? 1u + pick(2) : 0u);
            putHalf(a.data(), s, rare(4) ? rng() & 0x17u : 0u);
            a[s + 2u] = rare(12) ? 1u : 0u;
            const uint32_t count = 1u + pick(5);
            putHalf(a.data(), s + 4u, rare(8) ? 0xFFFFu : pick(count + (rare(6) ? 2u : 0u)));
            putHalf(a.data(), s + 0x10u, pick(count));
            put(a.data(), s + 8u, rare(6) ? 0.0f : rare(9) ? -1.0f : between(0.5f, 1.5f));
            put(a.data(), s + 0xCu, between(0.0f, 50.0f));
            putHalf(a.data(), s + 0x18u, 1u + pick(20));
            put(a.data(), s + 0x1Cu, rare(6) ? between(0.0f, 1.0f) : 1.0f);
            put32(s + 0x20u, bonesOf);
            put32(s + 0x28u, take(0x10u));
            if (i == 0u || rare(3))
                put32(s + 0x2Cu, rare(12) ? 0u : movements(count));
            if (rare(12))
            {
                const uint32_t effect = take(0x30u);
                put32(s + 0x30u, effect);
                put32(effect + 0x18u, pick(2) ? 0x4200000u : 0u);
                put32(effect + 0x24u, pick(2) ? 0x4210000u : 0u);
            }
            putHalf(a.data(), s + 0x4Cu, rare(3) ? rng() : rng() & 0xFE1Fu);
        }
        if (rare(3))
        {
            const uint32_t set = take(4u), things = take(64u);
            put32(m + 0x35Cu, set);
            put32(set, things);
            for (uint32_t i = 0; i < 8u; ++i)
                put32(things + 8u * i, pick(4) ? 0x4300000u + i : 0u);
        }
        put32(m + 0x360u, rare(2) ? 0x4400000u : 0u);
        if (rare(3))
        {
            const uint32_t extra = take(0x10u);
            put32(m + 0x37Cu, extra);
            put32(extra + 8u, pick(2));
        }
        // places for parts on bones
        const uint32_t list = take(8u), count = pick(5), places = take(0x50u * count + 16u);
        put32(m + 0x3F0u, list);
        putHalf(a.data(), list, count);
        put32(list + 4u, places);
        for (uint32_t i = 0; i < count; ++i)
        {
            matrix(places + 0x50u * i);
            put32(places + 0x50u * i + 0x40u, 100u + i);
            put32(places + 0x50u * i + 0x44u, pick(bones + 1u));
        }
        if (rare(10)) // looked for by name
            put32(m + 0x3F0u, 0u);
        put32(m + 0x3F4u, rare(8) ? 0x4500000u : 0u);
        if (rare(2))
        {
            const uint32_t file = take(0x10u), at = m + 0x3F8u;
            put32(at, file);
            putHalf(a.data(), file + 0xEu, pick(4) != 0u);
            putHalf(a.data(), at + 0xCu, pick(3) - 1u);
            putHalf(a.data(), at + 0x1Cu, pick(4) - 2u);
        }
        putHalf(a.data(), m + 0x418u, rare(2) ? 8u : 0u);
        put32(m + 0x420u, pick(2));
        for (uint32_t i = 0; i < 5u; ++i)
            if (depth < 2u && (plain ? i == 0u && depth == 0u : pick(3) == 0u))
            {
                const uint32_t part = self(self, depth + 1u);
                a[m + 12u * i + 0x3B4u] = static_cast<uint8_t>(pick(8) || plain ? 1u : 0u);
                put32(m + 12u * i + 0x3B8u, rare(12) ? 0u : part);
                put32(m + 12u * i + 0x3BCu, rare(3) ? 0xFFFFFFFFu : 100u + pick(count ? count : 1u));
            }
        return m;
    };
    const auto scene = [&] {
        next = start;
        put32(kGp - 0x45C0u, 0xA4u);
        put(a.data(), kStep, 1.0f / 30.0f);
        put32(0x960090u, kSetter);
        return model(model, 0u);
    };
    const auto begin = [&](uint32_t entry, uint32_t m) {
        R5900Context c{};
        for (int r = 1; r < 32; ++r)
            c.r[r] = _mm_set_epi32(rng(), rng(), rng(), rng());
        c.vu0_vf[0] = _mm_set_ps(1.0f, 0.0f, 0.0f, 0.0f);
        SET_GPR_U32(&c, 28, kGp);
        SET_GPR_U32(&c, 29, stackTop - 16u * pick(8));
        SET_GPR_U32(&c, 31, 0x123450u);
        SET_GPR_U32(&c, 4, m);
        c.pc = entry;
        return c;
    };
    b = a;
    unsigned long long calls = 0u;
    for (g_round = 0; g_round < 20000; ++g_round)
    {
        const uint32_t m = scene(), entry = pick(2) ? kUpdate : kDraw;
        const R5900Context first = begin(entry, m);
        g_waits = pick(3) == 0u;
        g_nativeStates = pick(3) != 0u;
        setEnabled(pick(30) != 0u);
        std::memcpy(b.data() + start, a.data() + start, next - start);
        std::memcpy(b.data() + kGp - 0x8000u, a.data() + kGp - 0x8000u, 0x8000u);
        std::memcpy(b.data() + 0x960000u, a.data() + 0x960000u, 0x100u);
        std::memcpy(b.data() + stackTop - 0x2000u, a.data() + stackTop - 0x2000u, 0x2000u);
        const auto run = [&](std::vector<uint8_t> &ram, R5900Context &c, bool on) {
            natives(on);
            g_log.clear();
            g_count = 0u;
            slot(entry)(ram.data(), &c, &runtime);
            while (c.pc != 0x123450u)
            {
                if (c.pc == kWait) // what it waited for is there: back into the middle of the guest functions
                {
                    ++g_waited;
                    c.pc = g_waitingFor;
                }
                else
                {
                    const auto code = std::prev(g_code.upper_bound(c.pc));
                    if (c.pc == code->first)
                        std::printf("restart at %X\n", c.pc), std::exit(1);
                    code->second(ram.data(), &c, &runtime);
                }
            }
        };
        R5900Context x = first, y = first;
        const bool native = g_nativeStates;
        g_nativeStates = false;
        run(a, x, false);
        g_nativeStates = native;
        const auto log = g_log;
        calls += log.size();
        run(b, y, true);
        if (g_log != log)
        {
            for (size_t i = 0; i < std::max(log.size(), g_log.size()); ++i)
                if (i >= log.size() || i >= g_log.size() || log[i] != g_log[i])
                {
                    for (size_t j = i > 6 ? i - 6 : 0; j < i + 8; ++j)
                        std::printf("%zu: %X native %X\n", j, j < log.size() ? log[j] : 0u, j < g_log.size() ? g_log[j] : 0u);
                    break;
                }
            CHECK(g_log == log);
        }
        for (int r = 16; r < 32; ++r)
            CHECK(std::memcmp(&x.r[r], &y.r[r], 16u) == 0);
        const uint32_t sp = getRegU32(&first, 29);
        const auto same = [&](uint32_t from, uint32_t to) {
            for (uint32_t i = from; i < to; i += 4u)
                if (word(a.data(), i) != word(b.data(), i) && (i < sp - 0x1000u || i >= sp))
                {
                    std::printf("%X (model %X): %08X native %08X\n", i, m, word(a.data(), i), word(b.data(), i));
                    return false;
                }
            return true;
        };
        CHECK(same(start, next) && same(kGp - 0x8000u, kGp) && same(stackTop - 0x2000u, stackTop));
        if (g_round % 2000 == 1999)
            CHECK(same(0u, PS2_RAM_SIZE));
    }
    logCounters();
    std::printf("words written down %llu, waits %u\n", calls, g_waited);
    setEnabled(true);
    g_waits = false;
    g_quiet = plain = true;
    g_nativeStates = true;
    const uint32_t m = scene();
    for (const uint32_t entry : {kUpdate, kDraw})
    {
        R5900Context first = begin(entry, m);
        double took[2];
        for (int on = 0; on < 2; ++on)
        {
            natives(on);
            const auto t = std::chrono::steady_clock::now();
            for (int i = 0; i < 20000; ++i)
            {
                R5900Context c = first;
                slot(entry)(a.data(), &c, &runtime);
            }
            took[on] = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t).count() / 20000.0;
        }
        std::printf("0x%X with one part on a bone: guest code %.2f us, native %.2f us (functions around it answer at once)\n", entry, took[0], took[1]);
    }
    std::printf("PASS\n");
}
