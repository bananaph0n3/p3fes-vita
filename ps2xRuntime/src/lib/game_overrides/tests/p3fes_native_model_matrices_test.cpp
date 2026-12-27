#include "../p3fes_native_model_matrices.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

// Unity build against the supplied translations. Missing indirect dependencies must never run.
#include "libm_sf_tan_0052e9e8_0x52e9e8.cpp"
#include "libm_sf_tan_0052ea18_0x52ea18.cpp"
#include "librphanim_rphanim_00464760_0x464760.cpp"
#include "librtquat_rtquat_004be310_0x4be310.cpp"
#include "librwcore_baframe_004cb270_0x4cb270.cpp"
#include "librwcore_basync_004cf3b0_0x4cf3b0.cpp"
#include "librwcore_basync_004cf4c0_0x4cf4c0.cpp"
#include "mdlManager_00312c70_0x312c70.cpp"
#include "librwcore_p2resort_004f7470_0x4f7470.cpp"
#include "mdlManager_00311730_0x311730.cpp"
#include "RtQuatConvertFromMatrix_0x4bdcb0.cpp"
#include "RwFrameDirty_0x4cae30.cpp"
#include "RwFrameGetLTM_0x4cb2f0.cpp"
#include "RwMatrixInvert_0x4c32a0.cpp"
#include "RwMatrixMultiply_0x4c2f30.cpp"
#include "RwMatrixRotate_0x4c31b0.cpp"
#include "RwMatrixScale_0x4c33d0.cpp"
#include "RwV3dNormalize_0x4c69f0.cpp"
#include "RwV3dTransformPoint_0x4c6be0.cpp"
#include "RwV3dTransformVector_0x4c6c60.cpp"
#define UNREACHED(name)                                                                                      \
    void name(uint8_t *, R5900Context *, PS2Runtime *)                                                       \
    {                                                                                                        \
        std::abort();                                                                                        \
    }
UNREACHED(librwcore_babinmtx_004c1d10_0x4c1d10)
UNREACHED(librwcore_babinmtx_004c1c50_0x4c1c50)
// Missing transitive guest bodies. Use the same host trig and small-angle
// rotation test doubles in both runs; this tests the splice, not RW trig.
void sinf_0x52e878(uint8_t *, R5900Context *c, PS2Runtime *)
{
    c->f[0] = std::sin(c->f[12]);
    c->pc = GPR_U32(c, 31);
}
void cosf_0x52e6d8(uint8_t *, R5900Context *c, PS2Runtime *)
{
    c->f[0] = std::cos(c->f[12]);
    c->pc = GPR_U32(c, 31);
}
void RwMatrixRotateOneMinusCosineSine_0x4c2fc0(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    float m[16]{};
    float a = 0.1f * c->f[13];
    m[0] = m[5] = std::cos(a);
    m[1] = std::sin(a);
    m[4] = -m[1];
    m[10] = 1;
    uint32_t flags = 3;
    std::memcpy(m + 3, &flags, 4);
    std::memcpy(ram + GPR_U32(c, 4), m, 64);
    c->pc = GPR_U32(c, 31);
}
UNREACHED(MatrixInvertGeneric_0x4c2860)

const uint32_t g_ps2RecompiledFunctionTableBase = 0x300000;
const uint32_t g_ps2RecompiledFunctionTableEnd = 0x540000;
const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0x240000 / 4;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[g_ps2RecompiledFunctionTableSlotCount]{};
namespace model = p3fes_native_model_matrices;
namespace
{
using U = uint32_t;
constexpr U entry = 0x311730, h = 0x10000, nodes = 0x11000, interp = 0x13000, out = 0x18000, root = 0x20000,
            ancestor = 0x30000, other = 0x31000, ext = 0x32000, sp = 0x40000, head = 0x96012c;
bool probe = false, interruptLoop = false, interruptScale = false;
U corruptAddress = 0;
U called = 0;
void guest(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt)
{
    ++called;
    if (interruptLoop && ctx->pc == 0x311a54)
    {
        interruptLoop = false;
        return;
    }
    if (probe)
        return;
    const bool fullCall = ctx->pc == entry;
    mdlManager_00311730_0x311730(ram, ctx, rt);
    if (fullCall && corruptAddress)
        ram[corruptAddress] ^= 1;
}
void check(bool ok, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "failure line %d\n", line);
        std::exit(1);
    }
}
#define CHECK_MODEL(x) check((x), __LINE__)
} // namespace
int main()
{
    auto bind = [](U a, PS2Runtime::RecompiledFunction fn) {
        g_ps2RecompiledFunctionTable[(a - 0x300000) / 4] = fn;
    };
    bind(entry, guest);
    bind(0x52abd8, [](uint8_t *, R5900Context *c, PS2Runtime *) {
        c->f[0] = std::acos(std::clamp(c->f[12], -1.f, 1.f));
        c->pc = GPR_U32(c, 31);
    });
    bind(0x52b380, [](uint8_t *, R5900Context *c, PS2Runtime *) {
        c->f[0] = std::atan2(c->f[12], c->f[13]);
        c->pc = GPR_U32(c, 31);
    });
    auto transform = [](uint8_t *ram, R5900Context *c, PS2Runtime *) {
        float v[3], m[16], res[3];
        std::memcpy(v, ram + GPR_U32(c, 5), 12);
        std::memcpy(m, ram + GPR_U32(c, 6), 64);
        for (int i = 0; i < 3; ++i)
            res[i] = v[0] * m[i] + v[1] * m[i + 4] + v[2] * m[i + 8] + (c->pc == 0x530000 ? m[i + 12] : 0.f);
        std::memcpy(ram + GPR_U32(c, 4), res, 12);
        c->pc = GPR_U32(c, 31);
    };
    bind(0x530000, transform);
    bind(0x530004, transform);
    bind(0x4c31b0, RwMatrixRotate_0x4c31b0);
    bind(0x52e878, sinf_0x52e878);
    bind(0x52e6d8, cosf_0x52e6d8);
    bind(0x4c2fc0, RwMatrixRotateOneMinusCosineSine_0x4c2fc0);
    bind(0x4bdcb0, RtQuatConvertFromMatrix_0x4bdcb0);
    bind(0x4be310, librtquat_rtquat_004be310_0x4be310);
    bind(0x4c69f0, RwV3dNormalize_0x4c69f0);
    bind(0x4c32a0, RwMatrixInvert_0x4c32a0);
    bind(0x4c6be0, RwV3dTransformPoint_0x4c6be0);
    bind(0x4c6c60, RwV3dTransformVector_0x4c6c60);
    bind(0x52e9e8, libm_sf_tan_0052e9e8_0x52e9e8);
    bind(0x52ea18, libm_sf_tan_0052ea18_0x52ea18);
    bind(0x4f7470, librwcore_p2resort_004f7470_0x4f7470);
    bind(0x464760, librphanim_rphanim_00464760_0x464760);
    bind(0x312c70, mdlManager_00312c70_0x312c70);
    bind(0x4c33d0, [](uint8_t *r, R5900Context *c, PS2Runtime *rt) {
        RwMatrixScale_0x4c33d0(r, c, rt);
        if (interruptScale && c->pc == 0x311c70)
        {
            interruptScale = false;
            c->pc = 0x530008; // suspended callee just before returning to the loop
        }
    });
    bind(0x4c2f30, RwMatrixMultiply_0x4c2f30);
    bind(0x4cae30, RwFrameDirty_0x4cae30);
    bind(0x4cb2f0, RwFrameGetLTM_0x4cb2f0);
    bind(0x4cb270, librwcore_baframe_004cb270_0x4cb270);
    bind(0x4cf4c0, librwcore_basync_004cf4c0_0x4cf4c0);
    bind(0x4cf3b0, librwcore_basync_004cf3b0_0x4cf3b0);
    ps2SetRecompiledFunctionTable(
        {g_ps2RecompiledFunctionTable, 0x300000, 0x540000, g_ps2RecompiledFunctionTableSlotCount});
    PS2Runtime runtime;
    auto mode = std::getenv("P3FES_NATIVE_MODEL_MATRICES");
    bool verify = mode && !std::strcmp(mode, "verify");
    if (mode && !std::strcmp(mode, "0"))
    {
        CHECK_MODEL(!model::install(runtime) && runtime.lookupFunction(entry) == guest);
        std::puts("PASS off");
        return 0;
    }
    CHECK_MODEL(model::install(runtime) && model::install(runtime));
    auto fn = runtime.lookupFunction(entry);
    std::vector<uint8_t> a(PS2_RAM_SIZE), b(a);
    std::mt19937 rng(311730);
    auto put = [&](U p, auto v) { std::memcpy(a.data() + p, &v, 4); };
    auto random = [&]() { return std::uniform_real_distribution<float>(-1, 1)(rng); };
    R5900Context initial{};
    initial.pc = entry;
    for (int j = 1; j < 32; ++j)
    {
        initial.r[j] = _mm_set1_epi32(j * 12345);
        initial.f[j] = random();
    }
    SET_GPR_U32((&initial), 4, h);
    SET_GPR_U32((&initial), 29, sp);
    SET_GPR_U32((&initial), 31, 0x123456);
    initial.vu0_vf[0] = _mm_set_ps(1, 0, 0, 0);
    for (int i = 1; i < 32; ++i)
        initial.vu0_vf[i] = _mm_set1_ps(random());
    initial.r[2] = _mm_set1_epi32(12345);
    initial.r[16] = _mm_set1_epi32(98765);
    U cases = 0, tested = 0;
    // vita-reject.txt was capped at 128 ops. The synthetic tail closes
    // the three outstanding pushes and includes a final sentinel POP.
    constexpr char shape[] = "0220200012000102022002201201001012032120120120120012120012012010001000220120100"
                             "1010120012001200120120120120120120012001200120120"
                             "10001000100001";
    static_assert(sizeof(shape) == 143);
    for (U fixture = 0; fixture < 130; ++fixture)
    {
        const U n = fixture == 0 ? 142 : fixture == 1 ? 256 : fixture - 1;
        const U variants = n == 142 ? 10u : n == 256 ? 1u : n >= 30 && n <= 80 ? 8u : 6u;
        for (U variant = 0; variant < variants; ++variant)
        {
            U flags = ((n - 1 + variant) % 8) * 0x1000 + (variant == 2 || variant == 3);
            if (variant >= 6)
                flags = 0x7000;
            if (n >= 142)
                flags = 0x3000;
            U stride = n >= 142 ? 36 : variant % 2 ? 40 : 36;
            for (U i = sp - 0x500; i < sp; ++i)
                a[i] = uint8_t(rng());
            put(h, flags);
            put(h + 4, n);
            put(h + 8, out);
            put(h + 16, nodes);
            put(h + 20, root);
            put(h + 24, other);
            put(h + 28, variant == 3 ? 1 : -1);
            put(h + 32, interp);
            put(other + 4, 2);
            put(other + 8, ext);
            put(other + 20, root);
            put(interp + 36, stride);
            U cb = n == 142 ? (variant == 0 ? 0x464760 : variant == 1 ? 0x4f7470 : 0x312c70) : 0x464760;
            put(interp + 60, cb);
            put(0x9571b0, variant % 2 ? 0x4f7470 : 0x464760);
            put(0x9571b4,
                n == 142 && (variant == 4 || variant == 5 || variant >= 8) ? interp + 76 + stride * 70 : 0);
            put(0x9571b8, n == 142 && variant >= 6 ? interp + 76 + stride * (variant == 9 ? 70 : 2) : 0);
            put(0x9571bc, 0x52000);
            put(0x52000, 1.25f);
            put(0x52004, -0.75f);
            put(0x52008, 0.125f);
            std::copy_n(a.begin() + 0x9571b0, 16, b.begin() + 0x9571b0);
            std::copy_n(a.begin() + 0x52000, 12, b.begin() + 0x52000);
            put(head, variant == 1 ? 0x50000 : head);
            put(head + 4, head);
            put(0x50004, head);
            put(root + 4, variant == 1 || variant == 2 || variant == 4 ? ancestor : 0);
            put(ancestor + 4, variant == 4 ? ancestor + 256 : 0);
            put(ancestor + 0xa0, variant == 4 ? ancestor + 256 : ancestor);
            put(ancestor + 256 + 4, 0);
            put(ancestor + 256 + 0xa0, ancestor + 256);
            a[ancestor + 256 + 3] = 3;
            a[ancestor + 3] = variant == 2 ? 3 : 0;
            for (U p : {ext + 64, ancestor + 16, ancestor + 80, ancestor + 272})
                for (U j = 0; j < 64; j += 4)
                    put(p + j, j == 12 ? 3.f : random());
            U depth = 0;
            for (U i = 0; i < n; ++i)
            {
                U f = root + 256 * i, k = interp + 76 + stride * i, op = rng() % 4;
                if (n == 128)
                    op = i < 31 ? 2 : i < 62 ? 1 : 3;
                if (depth == n - i)
                    op = 1;
                if ((op == 1 && !depth) || (op == 2 && (depth == 31 || depth + 2 > n - i)))
                    op = 0;
                if (op == 2)
                    ++depth;
                if (op == 1)
                    --depth;
                // Chain or a succession of two-child branches, then a terminal POP.
                if (variant == 6)
                    op = i + 1 == n ? 1 : 0;
                if (variant == 7)
                    op = i + 1 == n ? 1 : i + 2 < n && i % 3 == 0 ? 2 : i % 3 == 1 ? 1 : 0;
                if (n == 142)
                    op = shape[i] - '0';
                if (n == 256)
                    op = i == 255 ? 1 : 0;
                put(nodes + i * 16, i);
                put(nodes + i * 16 + 8, op);
                put(nodes + i * 16 + 12, (n < 142 && i && rng() % 5 == 0) ? 0 : f);
                put(f + 0xa0, root);
                a[f + 3] = variant == 3 ? 7 : 4;
                if (variant == 5 && n < 142)
                {
                    put(nodes + i * 16 + 12, 0);
                    if (!(flags & 0x2000))
                        put(h + 20, 0);
                }
                float x = random(), y = random(), z = random(), w = random();
                float inv = 1.f / std::sqrt(x * x + y * y + z * z + w * w);
                for (float t : {x, y, z, w})
                {
                    put(k + 8, t * inv);
                    k += 4;
                }
                for (int j = 0; j < 3; ++j)
                    put(k + 8 + 4 * j, 100 * random());
            }
            std::copy_n(a.begin(), 0x51000, b.begin());
            std::copy_n(a.begin() + head, 8, b.begin() + head);
            auto ref = initial, native = initial;
            mdlManager_00311730_0x311730(a.data(), &ref, &runtime);
            CHECK_MODEL(ref.pc == 0x123456);
            fn(b.data(), &native, &runtime);
            ++cases;
            ++tested;
            CHECK_MODEL(model::counters().native == cases);
            // Ignore only the expired guest stack (including wrapper and scale saves).
            std::copy(a.begin() + sp - 0x4f0, a.begin() + sp, b.begin() + sp - 0x4f0);
            if (a != b)
            {
                auto off = std::mismatch(a.begin(), a.end(), b.begin()).first - a.begin();
                std::fprintf(stderr, "n=%u variant=%u flags=%x diff %x expected %x actual %x\n", n, variant,
                             flags, U(off), a[off], b[off]);
                return 1;
            }
            CHECK_MODEL(ref.pc == native.pc && GPR_U64((&ref), 2) == GPR_U64((&native), 2));
            CHECK_MODEL(!std::memcmp(ref.r + 16, native.r + 16, 128));
            CHECK_MODEL(!std::memcmp(ref.r + 28, native.r + 28, 64));
            CHECK_MODEL(!std::memcmp(ref.f + 20, native.f + 20, 48));
            CHECK_MODEL(!model::counters().mismatches);
            if (!verify && n == 142 && variant <= 3)
            {
                constexpr int loops = 3000;
                auto timeCalls = [&](auto call, auto &memory) {
                    auto start = std::chrono::steady_clock::now();
                    for (int j = 0; j < loops; ++j)
                    {
                        auto state = initial;
                        call(memory.data(), &state, &runtime);
                        CHECK_MODEL(state.pc == 0x123456);
                    }
                    return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start)
                               .count() /
                           loops;
                };
                auto guestUs = timeCalls(&mdlManager_00311730_0x311730, a);
                auto nativeUs = timeCalls(fn, b);
                for (int trial = 1; trial < 3; ++trial)
                {
                    guestUs = std::min(guestUs, timeCalls(&mdlManager_00311730_0x311730, a));
                    nativeUs = std::min(nativeUs, timeCalls(fn, b));
                }
                CHECK_MODEL(model::counters().native == cases + 3 * loops);
                std::printf("142 bones cb=%x inner=%x guest %.3f us native %.3f us ratio %.2fx\n", cb,
                            variant % 2 ? 0x4f7470 : 0x464760, guestUs, nativeUs, guestUs / nativeUs);
                cases += 3 * loops;
            }
        }
    }
    CHECK_MODEL(model::counters().matches == (verify ? cases : 0));
    // A nested push pair spans the special bone. Test POP, PUSH and
    // terminal POP with the real loop, callback wrapper and scale helpers.
    const U state = 0x53000, opts = 0x54000, overrideMatrix = 0x55000, gp = 0x68000;
    put(0x960078, 0x530000);
    put(0x960080, 0x530004);
    U hybridCases = 0;
    for (U trial = 0; trial < 45; ++trial)
    {
        U n = 7 + rng() % 32, pos = trial % 3 == 0 ? 0 : trial % 3 == 1 ? n / 2 : n - 1;
        U kind = (trial / 3) % 3;
        auto c = initial;
        SET_GPR_U32((&c), 5, opts);
        SET_GPR_U32((&c), 6, state);
        SET_GPR_U32((&c), 7, kind == 0 ? overrideMatrix : 0);
        SET_GPR_U32((&c), 28, gp);
        put(h, trial % 2 ? 0x3000 : 0x7000);
        put(h + 4, n);
        put(h + 20, root);
        put(root + 4, 0);
        put(head, head);
        put(head + 4, head);
        put(interp + 60, trial % 4 ? 0x312c70 : 0x464760);
        put(interp + 36, 36);
        put(0x9571b0, trial % 2 ? 0x464760 : 0x4f7470);
        put(0x9571b4, interp + 76 + pos * 36);
        put(0x9571b8, interp + 76 + (trial % 2 ? pos : 0) * 36);
        put(opts, 0);
        put(state, kind == 2 ? 0x440 : 0x480);
        put(state + 4, 1.f);
        put(state + 8, 65.f);
        put(state + 12, 50.f);
        put(state + 28, 1.f);
        put(gp - 0x7f30, 57.29578f);
        for (U i = 0; i < 3; ++i)
        {
            put(state + 48 + 4 * i, 1.f + random() * 0.1f);
            put(state + 60 + 4 * i, random() * 30.f);
            put(overrideMatrix + 20 * i, 1.f);
        }
        put(overrideMatrix + 12, 3);
        for (U i = 0; i < n; ++i)
        {
            U k = interp + 76 + 36 * i, f = root + i * 256;
            put(nodes + i * 16, i == pos ? 0x1389 : i);
            put(nodes + i * 16 + 8, i < 2 ? 2 : i == n / 2 || i >= n - 2 ? 1 : 0);
            put(nodes + i * 16 + 12, f);
            put(f + 4, i ? root : 0);
            put(f + 0xa0, root);
            a[f + 3] = 4;
            for (U j = 0; j < 3; ++j)
            {
                put(k + 8 + 4 * j, random() * 0.04f);
                put(k + 24 + 4 * j, random() * 2);
            }
            put(k + 20, 1.f);
        }
        b = a;
        auto ref = c;
        mdlManager_00311730_0x311730(a.data(), &ref, &runtime);
        CHECK_MODEL(ref.pc == 0x123456);
        auto before = model::counters();
        interruptLoop = trial >= 27 && trial < 36;
        interruptScale = trial >= 36;
        fn(b.data(), &c, &runtime);
        CHECK_MODEL(model::counters().hybrid == before.hybrid + 1);
        if (trial >= 27)
        {
            if (trial >= 36)
            {
                CHECK_MODEL(!interruptScale && c.pc == 0x530008 && GPR_U32((&c), 31) == 0x311c70);
                c.pc = GPR_U32((&c), 31);
            }
            CHECK_MODEL(c.pc == (trial >= 36 ? 0x311c70 : 0x311a54) && !std::memcmp(b.data() + h + 4, &n, 4));
            fn(b.data(), &c, &runtime);
            CHECK_MODEL(model::counters().interrupted == before.interrupted + 1);
        }
        else if (verify)
            CHECK_MODEL(model::counters().matches == before.matches + 1);
        CHECK_MODEL(c.pc == ref.pc && GPR_U64((&c), 2) == 1);
        CHECK_MODEL(!std::memcmp(ref.r + 16, c.r + 16, 128) && !std::memcmp(ref.r + 28, c.r + 28, 64));
        CHECK_MODEL(!std::memcmp(ref.f + 20, c.f + 20, 48));
        std::copy(a.begin() + sp - 0x14a0, a.begin() + sp, b.begin() + sp - 0x14a0);
        if (a != b)
        {
            std::fprintf(stderr, "trial=%u diff=%x\n", trial,
                         U(std::mismatch(a.begin(), a.end(), b.begin()).first - a.begin()));
            return 1;
        }
        ++hybridCases;
    }
    std::printf("PASS %u hybrid incl 18 interruptions\n", hybridCases);
    put(h, 0x7000);
    put(h + 4, 128);
    put(interp + 60, 0x464760);
    put(interp + 36, 40);
    for (U i = 0; i < 128; ++i)
    {
        put(nodes + i * 16, i);
        put(nodes + i * 16 + 8, i < 31 ? 2 : i < 62 ? 1 : 3);
        put(nodes + i * 16 + 12, root + 256 * i);
    }
    b = a;
    if (verify)
    {
        auto clean = initial;
        mdlManager_00311730_0x311730(a.data(), &clean, &runtime);
        corruptAddress = out;
        auto c = initial;
        fn(b.data(), &c, &runtime);
        CHECK_MODEL(model::counters().mismatches == 1 && b[out] == (a[out] ^ 1));
    }
    put(h, 0x7000);
    put(h + 20, root);
    a[root + 3] = 4;
    probe = true;
    auto fallback = [&](U p, U val, U pc = entry, U sample = 0) {
        auto c = initial;
        c.pc = pc;
        U old;
        std::memcpy(&old, a.data() + p, 4);
        put(p, val);
        if (sample)
        {
            U address = h + sample * 64;
            std::memcpy(a.data() + address, a.data() + h, 36);
            SET_GPR_U32((&c), 4, address);
        }
        b = a;
        U prev = called;
        fn(b.data(), &c, &runtime);
        if (called == prev)
            std::fprintf(stderr, "missed fallback %x %x\n", p, val);
        CHECK_MODEL(called == prev + 1 && a == b && c.pc == pc);
        CHECK_MODEL(!std::memcmp(c.r + 16, initial.r + 16, 16 * 16));
        put(p, old);
    };
    fallback(h, 0x8000);
    fallback(interp + 60, 0x464120);
    fallback(h + 8, PS2_RAM_SIZE - 16);
    fallback(nodes + 127 * 16, 0x1389);
    put(nodes, 0x1389);
    fallback(nodes + 16, 0x1389);
    put(nodes, 0);
    fallback(nodes + 127 * 16 + 12, 0xfffffff0);
    fallback(nodes + 8, 1);
    fallback(nodes + 31 * 16 + 8, 2, entry, 1);
    fallback(h + 8, nodes, entry, 2);
    fallback(root + 0xa0, 0);
    fallback(head, 0x123);
    fallback(interp + 36, 12, entry, 3);
    fallback(interp + 76 + 8, 0x7fc00000, entry, 4);
    fallback(h + 4, 257, entry, 5);
    fallback(h + 4, 128, entry + 4);
    fallback(nodes + 8, 4, entry, 6);
    fallback(nodes + 127 * 16 + 8, 2, entry, 7);
    fallback(nodes + 12, other, entry, 8);
    fallback(nodes + 8, 1);
    put(interp + 60, 0x312c70);
    put(0x9571b4, interp + 76);
    fallback(0x9571b0, 0x464120);
    fallback(0x9571bc, 0);
    fallback(0x9571bc, out);
    CHECK_MODEL(model::counters().scaleFallback == 2);
    auto counts = model::counters();
    CHECK_MODEL(counts.hierarchy == 10 && counts.earlyPop == 2 && counts.pushOverflow == 1 &&
                counts.badOp == 1 && counts.unclosedPush == 1 && counts.mixedRoots == 1 &&
                counts.badCount == 1 && counts.overlap == 1 && counts.badKey == 1 && counts.badStride == 1);
    probe = false;
    corruptAddress = 0;
    constexpr U dirtyCases = 120;
    for (U trial = 0; trial < dirtyCases + U(verify); ++trial)
    {
        // A look-at on the root itself has no parent and skips the sync.
        const U layout = trial % 5;
        const bool external = layout < 3;
        const U first = root + 256 * U(external);
        const U n = trial % 7 == 1 ? 142 : 9 + rng() % 48;
        const U pos = layout == 0 ? 0 : layout == 2 || layout == 4 ? n - 1 :
                      n == 142 ? 34 : n / 2;
        const U outside = 1 + (trial / 5) % 20;
        const U depth = 5 + rng() % 4;
        constexpr U flags[] = {1, 3, 7};
        put(h, (trial / 15) % 2 ? 0x7000 : 0x3000);
        put(h + 4, n);
        put(h + 20, first);
        put(interp + 36, 36);
        put(interp + 60, 0x4f7470);
        put(state, 0x440);
        put(head, root + 8);
        put(head + 4, root + 8);
        put(root + 8, head);
        put(root + 12, head);
        // Insert each frame at its parent's child-list head. The bone chain
        // ends in siblings (op 3 retains their common parent).
        auto attach = [&](U f, U parent) {
            put(f + 4, parent);
            put(f + 0x98, 0);
            put(f + 0x9c, 0);
            if (parent)
            {
                std::memcpy(a.data() + f + 0x9c, a.data() + parent + 0x98, 4);
                put(parent + 0x98, f);
            }
            put(f + 0xa0, root);
            a[f + 3] = parent ? rng() & 4 : flags[(trial / 5) % 3];
            for (U offset : {16, 80})
            {
                U m = f + offset;
                std::fill_n(a.begin() + m, 64, 0);
                for (U j = 0; j < 3; ++j)
                {
                    put(m + 20 * j, 1.f);
                    put(m + 48 + 4 * j, random() * 20.f);
                }
                put(m + 12, 3);
            }
        };
        if (external)
            attach(root, 0);
        for (U i = 0; i < n; ++i)
        {
            U f = first + i * 256, k = interp + 76 + 36 * i;
            attach(f, i ? first + (std::min(i, depth) - 1) * 256 : external ? root : 0);
            put(nodes + i * 16, i == pos ? 0x1389 : i);
            put(nodes + i * 16 + 8, i < depth ? 0 : i == n - 1 ? 1 : 3);
            put(nodes + i * 16 + 12, f);
            for (U j = 0; j < 3; ++j)
            {
                put(k + 8 + 4 * j, random() * 0.04f);
                put(k + 24 + 4 * j, random() * 2);
            }
            put(k + 20, 1.f);
        }
        for (U i = U(external); i < outside; ++i)
            attach(root + (n + i) * 256, i == U(external) ? root : first + (rng() % n) * 256);

        auto c = initial;
        SET_GPR_U32((&c), 5, opts);
        SET_GPR_U32((&c), 6, state);
        SET_GPR_U32((&c), 7, 0);
        SET_GPR_U32((&c), 28, gp);
        auto ref = c;
        b = a;
        mdlManager_00311730_0x311730(a.data(), &ref, &runtime);
        const auto before = model::counters();
        if (trial == dirtyCases)
            corruptAddress = root + (n + outside - 1) * 256 + 0x50;
        fn(b.data(), &c, &runtime);
        const auto after = model::counters();
        if (corruptAddress)
            a[corruptAddress] ^= 1;
        std::copy(a.begin() + sp - 0x14a0, a.begin() + sp, b.begin() + sp - 0x14a0);
        if (a != b)
        {
            U off = U(std::mismatch(a.begin(), a.end(), b.begin()).first - a.begin());
            std::fprintf(stderr, "dirty trial=%u diff=%x expected=%x actual=%x\n", trial, off, a[off], b[off]);
            return 1;
        }
        CHECK_MODEL(ref.pc == 0x123456 && c.pc == ref.pc && GPR_U64((&c), 2) == GPR_U64((&ref), 2));
        CHECK_MODEL(!std::memcmp(ref.r + 16, c.r + 16, 128) && !std::memcmp(ref.r + 28, c.r + 28, 64));
        CHECK_MODEL(!std::memcmp(ref.f + 20, c.f + 20, 48));
        CHECK_MODEL(after.synced == before.synced + 1 && after.hybrid == before.hybrid + 1);
        CHECK_MODEL(after.matches == before.matches + (verify && !corruptAddress));
        CHECK_MODEL(after.mismatches == before.mismatches + (corruptAddress != 0));
    }
    std::printf("PASS %u dirty trees\n", dirtyCases);
    model::logCounters();
    model::logCounters();
    std::printf("PASS %u hierarchies, 22 fallbacks\n", tested);
}
