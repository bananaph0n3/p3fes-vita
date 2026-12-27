// Force-include the generated task, filter, Sky and Rp state setters (see task 15 report).
#include "../p3fes_native_overlays.cpp"
#include <random>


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
bool PS2Runtime::replaceFunction(uint32_t pc, RecompiledFunction fn)
{
    g_ps2RecompiledFunctionTable[(pc - g_ps2RecompiledFunctionTableBase) >> 2] = fn;
    return true;
}
PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t pc)
{
    return g_ps2RecompiledFunctionTable[(pc - g_ps2RecompiledFunctionTableBase) >> 2];
}
bool PS2Runtime::dispatchGuestBranch(uint8_t *ram, R5900Context *ctx, uint32_t target, uint32_t, uint32_t ret, GuestBranchKind, const char *)
{
    auto fn = g_ps2RecompiledFunctionTable[(target - g_ps2RecompiledFunctionTableBase) >> 2];
    if (!fn) { std::printf("no function %X\n", target); std::abort(); }
    ctx->pc = target;
    fn(ram, ctx, this);
    return ctx->pc == ret;
}
const uint32_t g_ps2RecompiledFunctionTableBase = 0x100000u;
const uint32_t g_ps2RecompiledFunctionTableEnd = 0x540000u;
const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0x440000u / 4u;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[g_ps2RecompiledFunctionTableSlotCount]{};

void librwcore_palquant_004d59d0_0x4d59d0(uint8_t *, R5900Context *ctx, PS2Runtime *)
{
    SET_GPR_U32(ctx, 2, 1);
    ctx->pc = getRegU32(ctx, 31);
}
void RpSkyTexCacheAccessSpeculate_0x4f0f30(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); }
void RpSkyTexCacheAccessRaster_0x4f1020(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); }

using namespace p3fes_native_overlays;
using p3fes::native_renderer::ScreenVertex;
struct Sample
{
    ScreenVertex vertex;
    uint64_t state[6];
};
static std::vector<Sample> stream;

static void record(uint8_t *ram, const ScreenVertex &v)
{
    Sample s{v, {}};
    unsigned i = 0;
    for (unsigned offset : {20272u, 17032u, 17048u, 17040u, 17072u, 17088u})
        std::memcpy(&s.state[i++], ram + gp - offset, 8);
    stream.push_back(s);
}

static void strip(uint8_t *ram, R5900Context *ctx, PS2Runtime *)
{
    if (getRegU32(ctx, 4) != 4 || getRegU32(ctx, 6) != 4) std::abort();
    for (unsigned i : {0u, 1u, 2u, 2u, 1u, 3u})
    {
        float p[12];
        std::memcpy(p, ram + getRegU32(ctx, 5) + i * 64, sizeof(p));
        ScreenVertex v;
        v.x = p[0]; v.y = p[1]; v.u = p[4]; v.v = p[5];
        v.z = p3fes_im2d::normalizedDepth(p[2], p3fes_im2d::inverseDepthRange(read<uint64_t>(ram, gp - 17088)));
        for (int k = 0; k < 4; ++k) v.color[k] = uint8_t(p[8 + k]);
        record(ram, v);
    }
    ctx->r[2] = _mm_cvtsi32_si128(1);
    ctx->pc = getRegU32(ctx, 31);
}

int main()
{
    alignas(PS2Runtime) static uint8_t storage[sizeof(PS2Runtime)];
    auto *rt = reinterpret_cast<PS2Runtime *>(storage);
    rt->replaceFunction(entry, K_FldFilter_Main_0x1d4610);
    rt->replaceFunction(sky, _rwSkySetRenderState_0x4d6b90);
    rt->replaceFunction(rp, RpSkyRenderStateSet_0x4d7f60);
    rt->replaceFunction(0x4D59D0, librwcore_palquant_004d59d0_0x4d59d0);
    rt->replaceFunction(0x4EDBA0, strip);
    if (!install(*rt, [] { return true; }, [](uint8_t *ram, std::vector<ScreenVertex> &&vs) {
        for (const auto &v : vs) record(ram, v);
    })) return 2;
    std::mt19937 rng(15);
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64), b;
    const auto put = [&](unsigned p, auto value) { std::memcpy(a.data() + p, &value, 4); };
    put(0x960090, sky);
    put(0x9600A0, 0x4EDBA0u);
    put(gp - 0x4A58, 0x20000u);
    for (unsigned round = 0; round < 1050; ++round)
    {
        const unsigned id = 1 + rng() % 6;
        put(gp - 0x4A50, id);
        put(gp - 0x4A4C, rng() % 7);
        put(gp - 0x4A48, round < 1000 ? 1.0f : 0.25f);
        put(gp - 0x4A44, 10.0f);
        put(gp - 0x4A54, int(rng() % 511) - 255);
        put(gp - 0x6A28, round % 2 ? 255u : rng() % 256);
        put(gp - 0x42FC, 0x30000u);
        put(gp - 17088, (rng() % 3) << 24);
        put(gp - 20272, rng() & 0x7f);
        for (unsigned i = 0; i < 7 * 292; ++i) a[0x20000 + i] = uint8_t(rng());
        put(0x20000 + 292 * id, round % 4);
        for (unsigned i = 0; i < 224; ++i)
        {
            const unsigned p = grid + 64 * i;
            put(p, float((i / 4 % 8 + i % 2) * 80));
            put(p + 4, float((i / 32 + i / 2 % 2) * 64));
            put(p + 8, float(rng()));
            put(p + 16, float(rng() % 100) / 100);
            put(p + 20, float(rng() % 100) / 100);
        }
        R5900Context x{};
        const bool throughTask = round % 2;
        x.pc = throughTask ? 0x1B5850 : entry;
        for (int i = 1; i < 32; ++i) x.r[i] = _mm_set_epi32(rng(), rng(), rng(), rng());
        SET_GPR_U32(&x, 28, gp);
        SET_GPR_U32(&x, 29, 0x1F00000);
        SET_GPR_U32(&x, 31, throughTask ? 0x194000 : 0x1B5860);
        x.f[20] = float(rng()); x.f[21] = float(rng());
        R5900Context y = x;
        b = a;
        stream.clear();
        const auto installed = rt->lookupFunction(entry);
        rt->replaceFunction(entry, original);
        (throughTask ? K_Fldrc_UpdateFilterTask_0x1b5850 : original)(a.data(), &x, rt);
        rt->replaceFunction(entry, installed);
        const auto expected = stream;
        stream.clear();
        (throughTask ? K_Fldrc_UpdateFilterTask_0x1b5850 : installed)(b.data(), &y, rt);
        if (a != b || x.pc != y.pc || getRegU32(&x, 2) != getRegU32(&y, 2) ||
            std::memcmp(x.r + 16, y.r + 16, 128) || std::memcmp(x.r + 28, y.r + 28, 64) ||
            std::memcmp(x.f + 20, y.f + 20, 48) || x.fcr31 != y.fcr31 ||
            stream.size() != 336 || expected.size() != 336 ||
            std::memcmp(stream.data(), expected.data(), 336 * sizeof(Sample)))
        {
            const size_t p = std::mismatch(a.begin(), a.end(), b.begin()).first - a.begin();
            std::printf("FAIL round=%u RAM=%zX pc=%X/%X draws=%zu/%zu\n", round, p, x.pc, y.pc, expected.size(), stream.size());
            return 1;
        }
    }
    logCounters();
    if (batches != 1000 || guest != 50) return 3;
    std::puts("PASS 1000 steady grids and 50 transitions");
}
