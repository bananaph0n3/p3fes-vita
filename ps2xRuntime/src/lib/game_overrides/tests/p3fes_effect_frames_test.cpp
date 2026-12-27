// Host differential test. Build with the generated directory on the include path.
#include "mdlEffect_003275d0_0x3275d0.cpp"
#include "mdlEffect_00322ab0_0x322ab0.cpp"
#include "mdlEffect_00322d10_0x322d10.cpp"
#include "mdlEffect_00322d40_0x322d40.cpp"
#include "mdlEffect_00322da0_0x322da0.cpp"
#include "RpMaterialSetTexture_0x494d50.cpp"
#include "RwTextureDestroy_0x4d0f00.cpp"
#include "mdlManager_00312c70_0x312c70.cpp"
#include "RwMatrixScale_0x4c33d0.cpp"
#include "librpmorph_rpmorph_00477050_0x477050.cpp"
#include "librpmorph_rpmorph_00474640_0x474640.cpp"
#include "librpmorph_rpmorph_004747f0_0x4747f0.cpp"
#include "mdlEffect_003322b0_0x3322b0.cpp"
#include "mdlEffect_003322f0_0x3322f0.cpp"
#include "effMisc_00357e30_0x357e30.cpp"
#include "mdlEffect_00323860_0x323860.cpp"
#include "mdlEffect_00321140_0x321140.cpp"
#include "librphanim_rphanim_00466ef0_0x466ef0.cpp"
#include "RwFrameDirty_0x4cae30.cpp"
#include "RwFrameGetLTM_0x4cb2f0.cpp"
#include "librwcore_baframe_004cb270_0x4cb270.cpp"
#include "RwMatrixMultiply_0x4c2f30.cpp"
#include "librwcore_p2resort_004f7470_0x4f7470.cpp"
#include "librphanim_rphanim_00464760_0x464760.cpp"
#include "../p3fes_native_effects.cpp"
#include "../p3fes_native_model_matrices.cpp"
#include <random>

#define SLOW(BITS, TYPE)                                                                                           \
    TYPE ps2SlowLoad##BITS(uint8_t *, R5900Context *, PS2Runtime *, uint32_t)                                      \
    {                                                                                                              \
        std::abort();                                                                                              \
    }                                                                                                              \
    void ps2SlowStore##BITS(uint8_t *, R5900Context *, PS2Runtime *, uint32_t, TYPE)                               \
    {                                                                                                              \
        std::abort();                                                                                              \
    }
SLOW(8, uint8_t)
SLOW(16, uint16_t)
SLOW(32, uint32_t)
SLOW(64, uint64_t)
SLOW(128, __m128i)
bool PS2Runtime::eeCheckpointSlow(uint32_t) noexcept
{
    return false;
}
void PS2Runtime::handleBreak(uint8_t *, R5900Context *)
{
    std::abort();
}
bool PS2Runtime::replaceFunction(uint32_t pc, RecompiledFunction fn)
{
    g_ps2RecompiledFunctionTable[(pc - g_ps2RecompiledFunctionTableBase) >> 2] = fn;
    return true;
}
PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t pc)
{
    return g_ps2RecompiledFunctionTable[(pc - g_ps2RecompiledFunctionTableBase) >> 2];
}
bool PS2Runtime::dispatchGuestBranch(uint8_t *ram, R5900Context *ctx, uint32_t target, uint32_t, uint32_t ret,
                                     GuestBranchKind, const char *)
{
    auto fn = g_ps2RecompiledFunctionTable[(target - g_ps2RecompiledFunctionTableBase) >> 2];
    if (!fn)
    {
        std::printf("no function %X\n", target);
        std::abort();
    }
    ctx->pc = target;
    fn(ram, ctx, this);
    return ctx->pc == ret;
}
const uint32_t g_ps2RecompiledFunctionTableBase = 0x100000u;
const uint32_t g_ps2RecompiledFunctionTableEnd = 0x540000u;
const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0x440000u / 4u;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[g_ps2RecompiledFunctionTableSlotCount]{};

bool PS2Runtime::hasFunction(uint32_t pc) const
{
    return g_ps2RecompiledFunctionTable[(pc - 0x100000) / 4] != nullptr;
}
bool PS2Runtime::isStopRequested() const
{
    return false;
}
#define NEVER(fn)                                                                                                  \
    void fn(uint8_t *, R5900Context *, PS2Runtime *)                                                               \
    {                                                                                                              \
        std::abort();                                                                                              \
    }
NEVER(mdlEffect_00321260_0x321260)
NEVER(_rwPluginRegistryDeInitObject_0x4c6560)
NEVER(RwRasterDestroy_0x4cde90)
NEVER(librwcore_babinmtx_004c1d10_0x4c1d10)
NEVER(librwcore_babinmtx_004c1c50_0x4c1c50)
NEVER(mdlEffect_003249e0_0x3249e0)
NEVER(mdlEffect_00324af0_0x324af0)
NEVER(mdlEffect_00325500_0x325500)
NEVER(mdlEffect_00326030_0x326030)
NEVER(librphanim_rphanim_00466730_0x466730)
NEVER(librwcore_basync_004cf4c0_0x4cf4c0)

static unsigned delegated;
static void guestSpy(uint8_t *, R5900Context *, PS2Runtime *)
{
    ++delegated;
}

int main()
{
    _mm_setcsr(_mm_getcsr() | 0x8040); // FTZ and denormals as zero
    alignas(PS2Runtime) static uint8_t storage[sizeof(PS2Runtime)];
    auto *rt = reinterpret_cast<PS2Runtime *>(storage);
    rt->replaceFunction(0x3275d0, mdlEffect_003275d0_0x3275d0);
    rt->replaceFunction(0x312c70, mdlManager_00312c70_0x312c70);
    rt->replaceFunction(0x4c33d0, RwMatrixScale_0x4c33d0);
    rt->replaceFunction(0x322ab0, mdlEffect_00322ab0_0x322ab0);
    rt->replaceFunction(0x322d10, mdlEffect_00322d10_0x322d10);
    rt->replaceFunction(0x322d40, mdlEffect_00322d40_0x322d40);
    rt->replaceFunction(0x322da0, mdlEffect_00322da0_0x322da0);
    rt->replaceFunction(0x494d50, RpMaterialSetTexture_0x494d50);
    rt->replaceFunction(0x4d0f00, RwTextureDestroy_0x4d0f00);
    rt->replaceFunction(0x477050, librpmorph_rpmorph_00477050_0x477050);
    rt->replaceFunction(0x474640, librpmorph_rpmorph_00474640_0x474640);
    rt->replaceFunction(0x4747f0, librpmorph_rpmorph_004747f0_0x4747f0);
    rt->replaceFunction(0x3322b0, mdlEffect_003322b0_0x3322b0);
    rt->replaceFunction(0x3322f0, mdlEffect_003322f0_0x3322f0);
    rt->replaceFunction(0x357e30, effMisc_00357e30_0x357e30);
    rt->replaceFunction(0x323860, mdlEffect_00323860_0x323860);
    rt->replaceFunction(0x321140, mdlEffect_00321140_0x321140);
    rt->replaceFunction(0x466ef0, librphanim_rphanim_00466ef0_0x466ef0);
    rt->replaceFunction(0x4cae30, RwFrameDirty_0x4cae30);
    rt->replaceFunction(0x4cb2f0, RwFrameGetLTM_0x4cb2f0);
    rt->replaceFunction(0x4cb270, librwcore_baframe_004cb270_0x4cb270);
    rt->replaceFunction(0x4c2f30, RwMatrixMultiply_0x4c2f30);
    rt->replaceFunction(0x4f7470, librwcore_p2resort_004f7470_0x4f7470);
    rt->replaceFunction(0x464760, librphanim_rphanim_00464760_0x464760);
    using U = uint32_t;
    constexpr U gp = 0x7d2cf0, sp = 0x1f00000;
    std::mt19937 rng(18);
    std::vector<uint8_t> a(PS2_RAM_SIZE), b;
    auto put = [&](U at, auto v) { std::memcpy(a.data() + at, &v, 4); };
    auto random = [&] { return std::uniform_real_distribution<float>(-1, 1)(rng); };
    auto fallback = [&](U pc, U arg, auto hook) {
        R5900Context x{};
        x.pc = pc;
        SET_GPR_U32(&x, 4, arg);
        SET_GPR_U32(&x, 28, gp);
        SET_GPR_U32(&x, 29, sp);
        b = a;
        auto y = x;
        unsigned before = delegated;
        hook(b.data(), &y, rt);
        if (delegated != before + 1 || a != b || std::memcmp(&x, &y, sizeof x))
            std::exit(5);
    };
    auto check = [&](U round, U pc, U arg, auto ref, auto hook) {
        R5900Context x{};
        for (int i = 1; i < 32; ++i)
        {
            x.r[i] = _mm_set1_epi32(rng());
            x.f[i] = random();
            x.vu0_vf[i] = _mm_set1_ps(random());
        }
        x.vu0_vf[0] = _mm_setr_ps(0, 0, 0, 1);
        x.pc = pc;
        SET_GPR_U32(&x, 4, arg);
        SET_GPR_U32(&x, 28, gp);
        SET_GPR_U32(&x, 29, sp);
        SET_GPR_U32(&x, 31, 0x123450);
        b = a;
        auto y = x;
        ref(a.data(), &x, rt);
        hook(b.data(), &y, rt);
        // Only expired callee stack storage is outside the comparison.
        std::copy(a.begin() + sp - 0x500, a.begin() + sp, b.begin() + sp - 0x500);
        if (a != b || x.pc != 0x123450 || x.pc != y.pc || GPR_U64(&x, 2) != GPR_U64(&y, 2) ||
            std::memcmp(x.r + 16, y.r + 16, 128) || std::memcmp(x.r + 28, y.r + 28, 64) ||
            std::memcmp(x.f + 20, y.f + 20, 48))
        {
            auto p = std::mismatch(a.begin(), a.end(), b.begin()).first - a.begin();
            std::printf("FAIL %X round=%u diff=%zX pc=%X/%X v0=%X/%X\n", pc, round, size_t(p), x.pc, y.pc,
                        getRegU32(&x, 2), getRegU32(&y, 2));
            std::exit(1);
        }
    };
    {
        using namespace p3fes_native_effects;
        g_mode = Mode::On;
        g_origDraw = rt->lookupFunction(kDraw);
        constexpr U D = 0x10000, E = 0x11000, P = 0x12000, T = 0x13000, A = 0x14000, B = 0x15000, R = 0x16000,
                    M = 0x17000, Q = 0x18000;
        put(gp - 0x4580, 0x80u);
        put(gp - 0x62C8, 2u);
        put(D + 0x4c, E);
        put(D + 0x50, Q);
        put(Q + 16, A);
        put(A + 128, B);
        put(B + 0x9c, R);
        put(A + 24, M + 256);
        put(M + 288, M + 512);
        put(M + 512, M);
        put(E + 16, 1u);
        put(E + 24, P);
        put(E + 32, T);
        put(T + 84, 3u);
        put(gp - 0x7ea0, 360.f);
        put(gp - 0x7e98, 180.f);
        put(gp - 0x7e88, -180.f);
        put(gp - 0x7e84, 361.f);
        put(gp - 0x7e80, -181.f);
        put(0x7b9274, 0x3276a0u);
        put(0x7b9280, 0x3276a0u);
        constexpr U anim = 0x90000, dict = 0x91000, track = 0x92000, clip = 0x93000, rows = 0x94000,
                    textures = 0x95000, texture = 0x96000, raster = 0x97000, colours = 0x98000;
        put(0x7b9278, 0x327ac8u);
        put(D + 0x44, anim);
        put(anim, dict);
        put(anim + 12, 1u);
        put(anim + 16, track);
        put(track + 12, clip);
        put(track + 16, rows);
        put(dict + 20, textures);
        put(textures, texture);
        put(texture, raster);
        put(dict, colours);
        put(clip + 4, 0u);
        put(gp - 0x7ea4, 1.f / 255);
        put(gp - 0x7e74, 359.f);
        put(gp - 0x7e70, -179.f);
        put(gp - 0x7e7c, 360.f);
        put(gp - 0x7e78, -180.f);
        for (U i = 0; i < 2800; ++i)
        {
            const U n = 1 + rng() % 64;
            put(E + 8, n);
            put(E + 12, i % 4 != 0 ? 1u : 0u);
            put(D + 12, i % 2 ? 4u : 1u);
            put(D + 4, rng());
            put(D + 84, random());
            put(D + 88, random());
            put(B + 0xa8, 0x27u);
            put(B + 0xa4, i % 2 ? 32u : 0u);
            if (i >= 1600)
            {
                put(D + 12, 2u);
                put(B + 0xa8, 0xa7u);
                put(B + 0x8c, 0x25000u);
                put(B + 0x90, 16u);
                put(M, i % 3 ? texture : 0u);
                put(texture + 84, 1 + rng() % 8);
                put(raster + 12, 1 + rng() % 512);
                put(raster + 16, 1 + rng() % 512);
                put(clip + 16, rng() % 8);
                put(clip + 12, 16u);
                for (U j = 0; j < 16; ++j)
                {
                    for (U k = 0; k < 16; k += 4)
                        put(rows + 24 * j + k, rng());
                    put(rows + 24 * j + 16, 0u);
                    put(rows + 24 * j + 20, random() * 300);
                    put(colours + 4 * j, rng());
                }
            }
            put(B + 0x54, 0x21000u);
            put(B + 0x74, 0x22000u);
            put(B + 0x6c, 0x23000u);
            put(B + 0x84, 0x24000u);
            for (U off : {0x58, 0x78, 0x70, 0x88})
                put(B + off, 16u);
            put(R + 0xd8, i % 3);
            put(R + 0xe8, 1u);
            for (U k = 0; k < 18; ++k)
                put(R + 0x140 + k * 4, 0x30000 + k * 0x1000);
            for (U k = 0; k < 8; ++k)
                put(T + k * 4, random());
            for (U j = 0; j < n; ++j)
            {
                U p = P + j * 32;
                for (U k = 0; k < 4; ++k)
                    put(p + k * 4, random());
                put(p + 16, i % 17 && rng() % 3 ? 0u : ~0u);
                if (i >= 1600 && i % 17 && rng() % 2)
                    put(p + 16, rng() % 500);
                put(p + 20, rng());
                put(p + 24, random());
                put(p + 28, random() * 990.f);
            }
            put(0x957920 + 68, rng());
            put(Q + 24, rng());
            check(i, kDraw, D, g_origDraw, drawHook);
        }
        for (U i = 0; i < 100; ++i)
        {
            put(D + 4, rng());
            put(D + 12, rng());
            put(E + 8, i % 2);
            put(E + 16, 1 - i % 2);
            check(i, kDraw, D, g_origDraw, drawHook);
        }
        if (g_stDraw.native != 2900)
            return 2;
        g_origDraw = guestSpy;
        put(E + 16, 1u);
        put(D + 12, 2u);
        put(anim + 12, 2u);
        fallback(kDraw, D, drawHook);
        put(D + 12, 4u);
        put(E + 24, D);
        fallback(kDraw, D, drawHook);
        logCounters();
        std::puts("PASS 2800 particle draws and 100 early exits");
    }
    {
        using namespace p3fes_native_model_matrices;
        auto ref = rt->lookupFunction(hierarchyEntry);
        rt->replaceFunction(entry, ref);
        if (!install(*rt))
            return 3;
        auto fn = rt->lookupFunction(hierarchyEntry);
        constexpr U h = 0x50000, nodes = 0x51000, interp = 0x53000, out = 0x58000, root = 0x60000,
                    ancestor = 0x80000, other = 0x81000, external = 0x82000;
        for (U i = 0; i < 1200; ++i)
        {
            U n = 2 + rng() % 99, stride = i % 3 ? 36 : 40;
            put(h, ((i % 8) << 12) | ((i >> 3) & 1));
            put(h + 4, n);
            put(h + 8, out);
            put(h + 16, nodes);
            put(h + 20, root);
            put(h + 24, other);
            put(h + 28, i % 5 ? 1u : ~0u);
            put(h + 32, interp);
            put(other + 4, 2u);
            put(other + 8, external);
            put(other + 20, root);
            U cb = rng() % 2 ? 0x464760u : 0x4f7470u;
            put(interp + 36, stride);
            put(interp + 60, i % 3 ? cb : 0x312c70u);
            put(0x9571b0, cb);
            put(0x9571b4, interp + 0x4c + (rng() % n) * stride);
            put(0x9571b8, interp + 0x4c + (rng() % n) * stride);
            put(0x9571bc, 0x85000u);
            for (U j = 0; j < 3; ++j)
                put(0x85000 + 4 * j, random());
            put(head, head);
            put(head + 4, head);
            put(root + 4, i % 3 ? ancestor : 0u);
            put(ancestor + 0xa0, ancestor);
            put(ancestor + 4, 0u);
            a[ancestor + 3] = rng() % 4;
            for (U k = 0; k < 128; k += 4)
            {
                put(ancestor + 16 + k, random());
                put(external + k, random());
            }
            for (U k = 4; k <= 0x500; k += 4)
                put(sp - k, rng());
            U depth = 0;
            for (U j = 0; j < n; ++j)
            {
                U f = root + j * 256, node = nodes + j * 16;
                U op = depth == n - j ? 1 : rng() % 4;
                if ((op == 1 && !depth) || (op == 2 && (depth + 1 >= n - j || depth >= 31)))
                    op = 0;
                depth += (op == 2) - (op == 1);
                put(node, j == 2 ? 0x1389u : j);
                put(node + 8, op);
                put(node + 12, rng() % 4 ? f : 0u);
                put(f + 0xa0, root);
                a[f + 3] = rng() % 16;
                for (U k = 8; k <= 32; k += 4)
                    put(interp + 0x4c + j * stride + k, random());
            }
            check(i, hierarchyEntry, h, ref, fn);
        }
        std::printf("Hierarchy native=%llu guest=%llu\n", stats.hierarchyNative, stats.hierarchyGuest);
        if (stats.hierarchyNative != 1200)
            return 4;
        hierarchyOriginal = guestSpy;
        put(interp + 60, 0x123450u);
        fallback(hierarchyEntry, h, fn);
        put(interp + 60, 0x464760u);
        put(h + 8, nodes);
        fallback(hierarchyEntry, h, fn);
        put(h + 8, out);
        put(h, 2u);
        fallback(hierarchyEntry, h, fn);
        std::printf("PASS 1200 hierarchy updates and %u clean fallbacks\n", delegated);
    }
}
