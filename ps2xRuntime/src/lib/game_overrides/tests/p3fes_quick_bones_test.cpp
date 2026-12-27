// Host test: stretches of bones (Plan::stretch) against the generated code of 0x311730 and 0x466EF0, with ordinary, huge, tiny and
// zero numbers in the keys and parents. Build as p3fes_native_frames_test.cpp says.
#include "../p3fes_native_model_matrices.cpp"
#include "librphanim_rphanim_00466ef0_0x466ef0.cpp"
#include "librphanim_rphanim_00466730_0x466730.cpp"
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

#include "p3fes_guest_test.h"
#include <cfenv>
#include <cmath>

using namespace p3fes_native_model_matrices;

// The second half of the rounds cuts results off, like the game thread (ps2_game_rounding.h). NEON rounds to the nearest all the
// same: there x, y, z of a matrix may differ from the guest code by no more than kFar of the largest number in that matrix.
#if defined(__arm__)
constexpr bool kApart = true;
#else
constexpr bool kApart = false;
#endif
constexpr double kFar = 1.0e-4;
unsigned long long g_same, g_other;
double g_farthest;
bool nearly(const uint8_t *a, const uint8_t *b, uint32_t from, uint32_t to, uint32_t first, uint32_t stride, uint32_t offset)
{
    const auto real = [](const uint8_t *ram, uint32_t p) { float v; std::memcpy(&v, ram + p, 4u); return static_cast<double>(v); };
    for (uint32_t i = from; i < to; i += 4u)
    {
        if (at32(a, i) == at32(b, i))
        {
            ++g_same;
            continue;
        }
        const uint32_t in = (i - first) % stride - offset, matrix = i - in % 64u;
        double most = 0.0;
        for (uint32_t k = 0u; k < 16u; ++k)
            if (k % 4u != 3u)
                most = std::max(most, std::fabs(real(a, matrix + 4u * k)));
        const double far = std::fabs(real(a, i) - real(b, i)) / most;
        if (i < first || in >= stride - offset || in / 4u % 4u == 3u || !(far <= kFar))
            return std::printf("%X: %08X native %08X, %g apart\n", i, at32(a, i), at32(b, i), far), false;
        ++g_other;
        g_farthest = std::max(g_farthest, far);
    }
    return true;
}

int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    slot(entry) = &mdlManager_00311730_0x311730;
    slot(hierarchyEntry) = &librphanim_rphanim_00466ef0_0x466ef0;
    slot(0x464760u) = &librphanim_rphanim_00464760_0x464760;
    slot(0x4F7470u) = &librwcore_p2resort_004f7470_0x4f7470;
    slot(0x4C2F30u) = &RwMatrixMultiply_0x4c2f30;
    slot(0x312C70u) = &mdlManager_00312c70_0x312c70;
    slot(0x4C33D0u) = &RwMatrixScale_0x4c33d0;
    slot(0x4CB270u) = &librwcore_baframe_004cb270_0x4cb270;
    slot(0x4CAE30u) = &RwFrameDirty_0x4cae30;
    slot(0x4CB2F0u) = &RwFrameGetLTM_0x4cb2f0;
    slot(0x4CF4C0u) = &librwcore_basync_004cf4c0_0x4cf4c0;
    slot(0x4CF3B0u) = &librwcore_basync_004cf3b0_0x4cf3b0;
    slot(0x466730u) = &librphanim_rphanim_00466730_0x466730;
    CHECK(install(runtime));
    constexpr U h = 0x10000u, nodes = 0x11000u, interp = 0x13010u, out = 0x18000u, other = 0x1D000u, above = 0x1E000u, ext = 0x1F000u, tree = 0x20000u, end = 0x31000u;
    Dice dice(48);
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b(a.size());
    uint8_t *ram = a.data();
    unsigned long long bones = 0u, wild = 0u;
    const auto number = [&](bool odd) {
        if (!odd || dice.pick(12) != 0u)
            return dice.between(-100.0f, 100.0f);
        const float big[8] = {0.0f, -0.0f, 1.0e-30f, 3.0e17f, -2.0e18f, 5.0e20f, 1.0e33f, -3.0e38f};
        return big[dice.pick(8)];
    };
    double took[2]{};
    // where the frames lie: often as in the round before, like in the game
    std::vector<U> places(140);
    for (U i = 0u; i < 140u; ++i)
        places[i] = i;
    constexpr int rounds = 20000;
    for (g_round = 0; g_round < 2 * rounds; ++g_round)
    {
        const bool cut = g_round >= rounds;
        std::fesetround(FE_TONEAREST); // the numbers of the test itself
        const bool whole = dice.pick(2) != 0u, odd = (!cut || !kApart) && dice.pick(3) == 0u;
        const U count = 1u + dice.pick(g_round % 50 == 0 ? 140u : 40u), stride = 36u + 4u * dice.pick(3), flags = dice.pick(8) * 0x1000u | dice.pick(2);
        for (U i = 0x10000u; i < tree; i += 4u)
            set32(ram, i, dice.any());
        for (U i = kStackTop - 0x800u; i < kStackTop; i += 4u)
            set32(ram, i, dice.any());
        set32(ram, h, flags);
        set32(ram, h + 4u, count);
        set32(ram, h + 8u, out);
        set32(ram, h + 16u, nodes);
        set32(ram, h + 20u, tree);
        set32(ram, h + 24u, other);
        set32(ram, h + 28u, dice.pick(2) ? 1u : 0xFFFFFFFFu);
        set32(ram, h + 32u, interp);
        set32(ram, other + 4u, 2u);
        set32(ram, other + 8u, ext);
        set32(ram, other + 20u, tree);
        set32(ram, interp + 36u, stride);
        set32(ram, interp + 60u, dice.pick(2) ? 0x464760u : 0x4F7470u);
        set32(ram, head, head);
        set32(ram, head + 4u, head);
        set32(ram, 0x9571B4u, 0u);
        set32(ram, 0x9571B8u, 0u);
        const bool hung = dice.pick(2) != 0u;
        if (dice.pick(3) == 0u)
            std::shuffle(places.begin() + 1, places.end(), dice.rng);
        const auto frame = [&](U i) { return tree + 0x100u * places[i]; };
        for (U i = 0u; i < count; ++i)
        {
            const U f = frame(i);
            for (U j = 0u; j < 0xA4u; j += 4u)
                set32(ram, f + j, dice.any());
            ram[f + 3u] = static_cast<uint8_t>(dice.pick(16) & 12u);
            set32(ram, f + 0xA0u, tree);
        }
        ram[tree + 3u] = static_cast<uint8_t>(dice.pick(16));
        if (ram[tree + 3u] & 3u) // already in the list
            set32(ram, tree + 8u, head), set32(ram, tree + 12u, head), set32(ram, head, tree + 8u), set32(ram, head + 4u, tree + 8u);
        set32(ram, tree + 4u, hung ? above : 0u);
        set32(ram, above + 4u, 0u);
        set32(ram, above + 0xA0u, above);
        ram[above + 3u] = 0u;
        for (U p : {ext + 64u, above + 16u, above + 80u})
            for (U j = 0u; j < 64u; j += 4u)
                setReal(ram, p + j, number(odd));
        U depth = 0u;
        for (U i = 0u; i < count; ++i)
        {
            U op = dice.pick(4);
            if (depth == count - i || (op == 2u && depth + 2u > count - i))
                op = depth == count - i ? 1u : 0u;
            if ((op == 1u && depth == 0u && i + 1u < count) || (op == 2u && depth == 30u))
                op = 0u;
            depth += op == 2u;
            depth -= op == 1u && depth != 0u;
            set32(ram, nodes + i * 16u, i);
            set32(ram, nodes + i * 16u + 8u, op);
            set32(ram, nodes + i * 16u + 12u, i != 0u && dice.pick(5) == 0u ? 0u : frame(i));
            const U key = interp + 0x4Cu + stride * i;
            float q[4], length = 0.0f;
            for (float &v : q)
                v = dice.between(-1.0f, 1.0f), length += v * v;
            for (U j = 0u; j < 4u; ++j)
                setReal(ram, key + 8u + 4u * j, odd && dice.pick(40) == 0u ? number(true) : q[j] / std::sqrt(length + 1.0e-9f));
            for (U j = 0u; j < 3u; ++j)
                setReal(ram, key + 24u + 4u * j, number(odd));
        }
        std::memcpy(b.data() + 0x10000u, ram + 0x10000u, end - 0x10000u);
        std::memcpy(b.data() + head, ram + head, 8u);
        std::memcpy(b.data() + 0x9571B0u, ram + 0x9571B0u, 16u);
        std::memcpy(b.data() + kStackTop - 0x800u, ram + kStackTop - 0x800u, 0x800u);
        R5900Context start = dice.context(whole ? entry : hierarchyEntry, {h});
        SET_GPR_U32(&start, 29, kStackTop);
        for (int i = 1; i < 32; ++i)
            start.vu0_vf[i] = _mm_set_ps(dice.between(-9.0f, 9.0f), 1.0f, 2.0f, 3.0f);
        R5900Context x = start, y = start;
        std::fesetround(cut ? FE_TOWARDZERO : FE_TONEAREST);
        const auto t0 = std::chrono::steady_clock::now();
        (whole ? &mdlManager_00311730_0x311730 : &librphanim_rphanim_00466ef0_0x466ef0)(ram, &x, &runtime);
        const auto t1 = std::chrono::steady_clock::now();
        (whole ? &hook : &hierarchyHook)(b.data(), &y, &runtime);
        took[0] += std::chrono::duration<double, std::micro>(t1 - t0).count();
        took[1] += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t1).count();
        CHECK(x.pc == kReturn && y.pc == kReturn);
        CHECK(sameSaved(x, y));
        CHECK(GPR_U64((&x), 2) == GPR_U64((&y), 2));
        if (cut && kApart)
        {
            std::fesetround(FE_TONEAREST);
            CHECK(sameMemory(a, b, 0x10000u, out, kStackTop) && sameMemory(a, b, other, tree, kStackTop));
            CHECK(nearly(ram, b.data(), out, other, out, 64u, 0u) && nearly(ram, b.data(), tree, end, tree, 0x100u, 0x10u));
        }
        else
            CHECK(sameMemory(a, b, 0x10000u, end, kStackTop));
        CHECK(sameMemory(a, b, head, head + 8u, kStackTop) && sameMemory(a, b, 0x9571B0u, 0x9571C0u, kStackTop));
        bones += count;
        wild += odd;
    }
    const Counters c = counters();
    std::printf("PASS: %llu bones, %llu hierarchies with odd numbers; native %llu + %llu, sorted %llu, left to the guest %llu, bones in stretches %llu\n", bones, wild,
                static_cast<unsigned long long>(c.native), static_cast<unsigned long long>(c.hierarchyNative), static_cast<unsigned long long>(c.sorted),
                2ull * rounds - static_cast<unsigned long long>(c.native + c.hierarchyNative), static_cast<unsigned long long>(c.quickBones));
    if (kApart)
        std::printf("results cut off, NEON to the nearest: %llu numbers the same, %llu others, at most %.2g of the matrix apart\n", g_same, g_other, g_farthest);
    std::printf("per bone: guest code %.3f us, native %.3f us\n", took[0] / static_cast<double>(bones), took[1] / static_cast<double>(bones));
}
