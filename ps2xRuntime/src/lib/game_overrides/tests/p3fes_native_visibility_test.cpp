// Differential test: p3fes_native_visibility.cpp against the generated functions. Build as p3fes_native_frames_test.cpp says.
#include "RpAtomicGetWorldBoundingSphere_0x4912b0.cpp"
#include "RwCameraFrustumTestSphere_0x4c9df0.cpp"
#include "RwFrameDirty_0x4cae30.cpp"
#include "RwFrameGetLTM_0x4cb2f0.cpp"
#include "RwV3dTransformPoint_0x4c6be0.cpp"
#include "vectorASMMultPointSingle_0x4e3ec0.cpp"
#include "../p3fes_native_visibility.cpp"
#include <random>
#include <vector>
using namespace p3fes_native_visibility;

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
void _rpAtomicResyncInterpolatedSphere_0x491100(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); } // not under test
void librwcore_basync_004cf4c0_0x4cf4c0(uint8_t *ram, R5900Context *c, PS2Runtime *) // stands for the matrix update
{
    ram[GPR_U32(c, 4) + 3u] &= 0xFEu;
    c->pc = GPR_U32(c, 31);
}
const uint32_t g_ps2RecompiledFunctionTableBase = 0x480000, g_ps2RecompiledFunctionTableEnd = 0x500000;
const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0x80000 / 4;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[0x80000 / 4]{};
Fn g_part;
bool PS2Runtime::hasFunction(uint32_t pc) const { return pc == kFieldPart ? g_part != nullptr : pc >= 0x480000 && pc < 0x500000 && g_ps2RecompiledFunctionTable[(pc - 0x480000) / 4]; }
PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t pc)
{
    return !hasFunction(pc) ? nullptr : pc == kFieldPart ? g_part : g_ps2RecompiledFunctionTable[(pc - 0x480000) / 4];
}
bool PS2Runtime::replaceFunction(uint32_t pc, RecompiledFunction fn)
{
    (pc == kFieldPart ? g_part : g_ps2RecompiledFunctionTable[(pc - 0x480000) / 4]) = fn;
    return true;
}
bool PS2Runtime::dispatchGuestBranch(uint8_t *ram, R5900Context *c, uint32_t target, uint32_t, uint32_t ret, GuestBranchKind, const char *)
{
    c->pc = target;
    lookupFunction(target)(ram, c, this);
    return c->pc == ret;
}
#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s (round %d)\n", __LINE__, #x, round); std::exit(1); } } while (0)
unsigned g_partRuns;

int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    runtime.replaceFunction(kSphere, &RpAtomicGetWorldBoundingSphere_0x4912b0);
    runtime.replaceFunction(kFrustum, &RwCameraFrustumTestSphere_0x4c9df0);
    runtime.replaceFunction(0x4cae30, &RwFrameDirty_0x4cae30);
    runtime.replaceFunction(0x4cb2f0, &RwFrameGetLTM_0x4cb2f0);
    runtime.replaceFunction(0x4c6be0, &RwV3dTransformPoint_0x4c6be0);
    runtime.replaceFunction(0x4e3ec0, &vectorASMMultPointSingle_0x4e3ec0);
    runtime.replaceFunction(0x491100, &_rpAtomicResyncInterpolatedSphere_0x491100);
    runtime.replaceFunction(0x4cf4c0, &librwcore_basync_004cf4c0_0x4cf4c0);
    g_part = [](uint8_t *, R5900Context *c, PS2Runtime *) { ++g_partRuns; c->pc = GPR_U32(c, 31); };
    int round = 0;
    CHECK(install(runtime) && install(runtime));
    std::mt19937 rng(5);
    const auto pick = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
    const auto real = [&](float r) { return std::uniform_real_distribution<float>(-r, r)(rng); };
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    const auto put = [&](uint32_t at, auto v) { std::memcpy(a.data() + at, &v, sizeof v); };
    constexpr uint32_t atomic = 0x10000u, frame = 0x10100u, camera = 0x10200u, list = 0x10400u, kBack = 0x480000u;
    unsigned results[3]{};
    put(list, atomic);
    put(kRwGlobals, camera);
    put(kRwGp - 0x43E0u, 0x100u);
    put(kRwGlobals + 0x108u, kTransformPoint);
    b = a;
    for (round = 0; round < 300000; ++round)
    {
        const float unit = pick(3u) == 0u ? 3.f : 1.f;
        for (uint32_t k = 0; k < 16u; ++k)
            put(frame + 0x50u + 4u * k, pick(12u) == 0u ? 0.f : real(k < 12u ? unit : 900.f));
        put(frame + 0x5Cu, static_cast<uint32_t>(rng() & 0x20003u));
        put(frame + 0xA0u, frame);
        a[frame + 3u] = static_cast<uint8_t>(pick(3u) == 0u ? pick(4u) : 0u);
        put(atomic + 4u, frame);
        a[atomic + 3u] = static_cast<uint8_t>(pick(2u) | pick(2u) * 4u);
        for (uint32_t k = 0; k < 8u; ++k)
            put(atomic + 0x1Cu + 4u * k, k % 4u == 3u ? std::abs(real(300.f)) : real(900.f));
        put(atomic + 0x4Cu, pick(4u) * 4u);
        const float way = pick(50u) == 0u ? 1e30f : 1000.f;
        for (uint32_t p = 0; p < 6u; ++p)
        {
            const float x = real(1.f), y = real(1.f), z = real(1.f), n = std::sqrt(x * x + y * y + z * z) + 1e-9f;
            for (uint32_t k = 0; k < 4u; ++k)
                put(camera + 0x94u + p * 0x14u + 4u * k, k == 0u ? x / n : k == 1u ? y / n : k == 2u ? z / n : 600.f + real(way));
        }
        std::memcpy(b.data() + 0x10000u, a.data() + 0x10000u, 0x1000u);
        const auto run = [&](std::vector<uint8_t> &ram, Fn function, uint32_t pc, uint32_t a0, uint32_t a1) {
            R5900Context c{};
            c.vu0_vf[0] = _mm_set_ps(1, 0, 0, 0);
            SET_GPR_U32((&c), 4, a0);
            SET_GPR_U32((&c), 5, a1);
            SET_GPR_U32((&c), 28, kRwGp);
            SET_GPR_U32((&c), 29, 0x1f00000u);
            SET_GPR_U32((&c), 31, kBack);
            c.pc = pc;
            function(ram.data(), &c, &runtime);
            CHECK(c.pc == kBack && GPR_U32((&c), 29) == 0x1f00000u);
            return GPR_U32((&c), 2);
        };
        g_enabled = false; // the guest's own code calls through the same table
        const uint32_t s = run(a, g_sphere, kSphere, atomic, 0u), f = run(a, g_frustum, kFrustum, camera, s);
        g_enabled = true;
        const auto before = g_partRuns;
        if (pick(2u))
        {
            run(b, &fieldPartHook, kFieldPart, list, 0u);
            CHECK(g_partRuns != before || f == 0u); // left out only what the camera does not see
        }
        CHECK(s == atomic + 0x2Cu && run(b, &sphereHook, kSphere, atomic, 0u) == s);
        CHECK(run(b, &frustumHook, kFrustum, camera, s) == f);
        ++results[f];
        CHECK(std::memcmp(a.data() + 0x10000u, b.data() + 0x10000u, 0x1000u) == 0);
    }
    std::printf("outside %u edge %u inside %u\n", results[0], results[1], results[2]);
    CHECK(results[0] > 20000u && results[1] > 20000u && results[2] > 2000u && g_moved > 50000u && g_known > 50000u && g_partsSkipped > 5000u);
    logCounters();
    std::puts("PASS");
}
