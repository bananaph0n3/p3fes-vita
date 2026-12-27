// Host test. Build as p3fes_native_frames_test.cpp says.
#include "../p3fes_native_user_data.cpp"
#include "K_Clump_MatUsrDataGetInt_0x1a6400.cpp"
#include "K_Clump_MatUsrDataHasData_0x1a64f0.cpp"
#include "RpMaterialGetUserDataArrayCount_0x48ee80.cpp"
#include "RpMaterialGetUserDataArray_0x48eed0.cpp"
#include "RpUserDataArrayGetName_0x48ef10.cpp"
#include "RpUserDataArrayGetFormat_0x48ef20.cpp"
#include "RpUserDataArrayGetInt_0x48ef40.cpp"
#include "strcmp_0x524128.cpp"
#include "mdlManager_00315f50_0x315f50.cpp"
#include "k_clump_001a7910_0x1a7910.cpp"
#include "k_clump_001a74b0_0x1a74b0.cpp"
#include "RpGeometryForAllMaterials_0x4932c0.cpp"
#include "k_fldrc_001b5a30_0x1b5a30.cpp"
#include <cassert>
#include <random>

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

void RpMaterialAddUserDataArray_0x48ee70(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); } // not under test
void librpusrdat_rpusrdat_0048efa0_0x48efa0(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); }
bool PS2Runtime::dispatchGuestBranch(uint8_t *ram, R5900Context *c, uint32_t target, uint32_t, uint32_t ret, GuestBranchKind, const char *)
{
    c->pc = target;
    lookupFunction(target)(ram, c, this);
    return c->pc == ret;
}
void ps2_stubs::strcmp(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    SET_GPR_S32(c, 2, std::strcmp(reinterpret_cast<char *>(ram + GPR_U32(c, 4)), reinterpret_cast<char *>(ram + GPR_U32(c, 5))));
    c->pc = GPR_U32(c, 31);
}

int main()
{
    using namespace p3fes_native_user_data;
    auto bind = [](uint32_t pc, GuestFunction fn) { g_ps2RecompiledFunctionTable[(pc - 0x100000) / 4] = fn; };
    bind(kGetInt, K_Clump_MatUsrDataGetInt_0x1a6400);
    bind(kHasData, K_Clump_MatUsrDataHasData_0x1a64f0);
    bind(0x48ee80, RpMaterialGetUserDataArrayCount_0x48ee80);
    bind(0x48eed0, RpMaterialGetUserDataArray_0x48eed0);
    bind(0x48ef10, RpUserDataArrayGetName_0x48ef10);
    bind(0x48ef20, RpUserDataArrayGetFormat_0x48ef20);
    bind(0x48ef40, RpUserDataArrayGetInt_0x48ef40);
    bind(0x524128, strcmp_0x524128);
    bind(0x315f50, mdlManager_00315f50_0x315f50);
    bind(0x1a7910, k_clump_001a7910_0x1a7910);
    bind(0x4932c0, RpGeometryForAllMaterials_0x4932c0);
    bind(0x1a74b0, k_clump_001a74b0_0x1a74b0);
    bind(0x1b5a30, k_fldrc_001b5a30_0x1b5a30);
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    const char *mode = std::getenv("P3FES_NATIVE_USER_DATA");
    if (mode && *mode == '0')
    {
        assert(!install(runtime) && runtime.lookupFunction(kGetInt) == K_Clump_MatUsrDataGetInt_0x1a6400);
        return 0;
    }
    assert(install(runtime) && install(runtime));
    assert(g_verify == (mode && !std::strcmp(mode, "verify")));
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    auto put = [&](uint32_t at, uint32_t value) { std::memcpy(&ram[at], &value, 4); };
    constexpr uint32_t gp = 0x90000, mat = 0x10000, base = 0x11000, key = 0x12001, ra = 0x123450;
    put(gp - 0x4510, 32);
    put(mat + 36, base);
    put(0, 0x87654321);
    const char *names[] = {"", "a", "ab", "abc", "abcd", "abce", "colour"};
    std::mt19937 rng(123);
    R5900Context start{};
    SET_GPR_U32(&start, 28, gp);
    SET_GPR_U32(&start, 4, mat);
    SET_GPR_U32(&start, 5, key);
    SET_GPR_U32(&start, 29, 0x80000);
    SET_GPR_U32(&start, 31, ra);
    for (unsigned round = 0; round < 4096; ++round)
    {
        const unsigned total = round ? rng() % 9 : 2;
        put(mat + 32, total);
        std::strcpy(reinterpret_cast<char *>(&ram[key]), names[round ? rng() % 7 : 2]);
        for (unsigned i = 0; i < total; ++i)
        {
            const uint32_t slot = base + i * 16, name = 0x13000 + i * 16 + rng() % 4, data = 0x14000 + i * 4;
            put(slot, name);
            put(slot + 4, round ? rng() % 5 : i);
            put(slot + 8, rng() % 4);
            put(slot + 12, round && rng() % 4 == 0 ? 0 : data);
            put(data, round ? rng() : 0x80000001);
            std::strcpy(reinterpret_cast<char *>(&ram[name]), names[round ? rng() % 7 : 2]);
        }
        for (auto pc : {kGetInt, kHasData})
        {
            auto a = start, b = start;
            a.pc = b.pc = pc;
            (pc == kGetInt ? g_getInt : g_hasData)(ram.data(), &a, &runtime);
            assert(a.pc == ra);
            runtime.lookupFunction(pc)(ram.data(), &b, &runtime);
            assert(b.pc == ra && GPR_S64(&a, 2) == GPR_S64(&b, 2));
            if (!round && pc == kGetInt)
                assert(GPR_S64(&b, 2) == -2147483647);
        }
    }
    assert(g_bad == 0 && g_unwound == 0 && (g_verify ? g_ok : g_native) + g_fallback == 8192);
    logCounters();
    if (!g_verify)
    {
        // Colours of a part's materials.
        constexpr uint32_t atomic = 0x20000, geometry = 0x20100, list = 0x20200, order = 0x20300, colour = 0x20310;
        auto real = [&](uint32_t at, float v) { std::memcpy(&ram[at], &v, 4); };
        std::strcpy(reinterpret_cast<char *>(&ram[kOwnColour]), "own");
        std::strcpy(reinterpret_cast<char *>(&ram[kFieldColour]), "first");
        std::strcpy(reinterpret_cast<char *>(&ram[kFieldColourKept]), "kept");
        put(atomic + 0x18, geometry);
        put(geometry + 0x20, list);
        real(gp - 0x7DE8, 0.003921569f);
        put(order, colour);
        std::vector<uint8_t> other(PS2_RAM_SIZE);
        for (unsigned round = 0; round < 60000; ++round)
        {
            const unsigned count = rng() % 6;
            put(geometry + 8, rng());
            put(geometry + 0x24, count);
            for (unsigned i = 0; i < count; ++i)
            {
                const uint32_t material = 0x21000 + i * 0x100, arrays = material + 0x40;
                put(list + 4 * i, material);
                put(material + 4, rng());
                put(material + 32, 3);
                put(material + 36, arrays);
                const uint32_t names[]{kOwnColour, kFieldColour, kFieldColourKept};
                for (unsigned k = 0; k < 3; ++k)
                {
                    put(arrays + 16 * k, names[k]);
                    put(arrays + 16 * k + 4, 1);
                    put(arrays + 16 * k + 8, 1);
                    put(arrays + 16 * k + 12, material + 0x80 + 4 * k);
                    put(material + 0x80 + 4 * k, rng());
                }
            }
            put(order + 4, rng());
            put(colour, rng());
            for (unsigned c = 0; c < 4; ++c)
                real(order + 0x20 + 4 * c, (rng() % 1000) / (rng() % 4 ? 1000.f : 300.f));
            const bool tinting = round % 2;
            auto a = start, b = start;
            SET_GPR_U32(&a, 4, atomic);
            SET_GPR_U32(&a, 5, tinting ? order : order + 0x20);
            b = a;
            a.pc = b.pc = tinting ? 0x315F50 : 0x1A7910;
            std::memcpy(&other[0x20000], &ram[0x20000], 0x2000);
            (tinting ? g_tint : g_fade)(ram.data(), &a, &runtime);
            const auto native = g_tinted + g_faded;
            other.swap(ram);
            std::memcpy(&ram[gp - 0x8000], &other[gp - 0x8000], 0x8000);
            for (uint32_t name : {kOwnColour, kFieldColour, kFieldColourKept})
                std::memcpy(&ram[name], &other[name], 8);
            runtime.lookupFunction(b.pc)(ram.data(), &b, &runtime);
            other.swap(ram);
            assert(a.pc == ra && b.pc == ra && g_tinted + g_faded == native + 1);
            if (tinting)
                assert(GPR_U32(&a, 2) == GPR_U32(&b, 2));
            assert(!std::memcmp(&ram[0x20000], &other[0x20000], 0x2000));
            for (unsigned i = 0; i < count; ++i)
                ram[0x21007 + i * 0x100] = rng() % 3 ? rng() % 255 : 255;
            uint32_t flags[2];
            for (GuestFunction function : {g_forAll, &forAllMaterials})
            {
                auto c = start;
                SET_GPR_U32(&c, 4, geometry);
                SET_GPR_U32(&c, 5, kIsOpaque);
                SET_GPR_U32(&c, 6, order);
                c.pc = kForAllMaterials;
                put(order, 0);
                function(ram.data(), &c, &runtime);
                assert(c.pc == ra && getRegU32(&c, 2) == geometry);
                std::memcpy(&flags[function == &forAllMaterials], &ram[order], 4);
            }
            assert(flags[0] == flags[1]);
            put(order, colour);
        }
    }
    // A sentinel original avoids actually executing invalid loads and unbounded strcmp.
    g_getInt = g_hasData = [](uint8_t *, R5900Context *ctx, PS2Runtime *) { ctx->pc = 0xdead; };
    put(mat + 32, 1);
    put(base, key);
    put(base + 4, 1);
    put(base + 12, mat);
    ram.back() = 1;
    for (auto pc : {kGetInt, kHasData})
    {
        auto probe = [&](uint32_t at, uint32_t value, unsigned reg = 0) {
            auto c = start;
            c.pc = pc + (at == 0 && !reg ? 4 : 0);
            const auto old = r32(ram.data(), at);
            if (reg)
                SET_GPR_U32(&c, reg, value);
            else
                put(at, value);
            runtime.lookupFunction(pc)(ram.data(), &c, &runtime);
            assert(c.pc == 0xdead);
            put(at, old);
        };
        probe(0, 0);
        probe(0, mat + 1, 4);
        probe(0, 0x80010000, 4);
        probe(0, 0, 28);
        probe(0, PS2_RAM_SIZE - 1, 5);
        probe(gp - 0x4510, 0xfffffffc);
        probe(mat + 36, 0);
        probe(mat + 36, PS2_RAM_SIZE - 4);
        probe(mat + 32, 0x7fffffff);
        probe(base, PS2_RAM_SIZE - 1);
        probe(base + 12, mat + 1);
        if (g_verify)
        {
            auto c = start;
            c.pc = pc;
            runtime.lookupFunction(pc)(ram.data(), &c, &runtime);
        }
    }
    assert(g_unwound == (g_verify ? 2 : 0) && !g_bad);
    logCounters();
}
