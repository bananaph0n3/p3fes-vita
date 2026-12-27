// Host test of the native loop of 0x34DC00 (effects made of little models, p3fes_native_effects.cpp) against the generated code:
// the matrices, colours and frame flags every drawn part sees, all memory but the stack, the saved registers, and calls that
// have to wait in the middle. Build with the generated directory on the include path (ht.sh, at.sh).
#include "RpClumpForAllAtomics_0x4916d0.cpp"
#include "RpClumpRender_0x491630.cpp"
#include "RwFrameGetLTM_0x4cb2f0.cpp"
#include "RwMatrixMultiply_0x4c2f30.cpp"
#include "RwMatrixRotate_0x4c31b0.cpp"
#include "RwMatrixRotateOneMinusCosineSine_0x4c2fc0.cpp"
#include "RwMatrixScale_0x4c33d0.cpp"
#include "RwMatrixTranslate_0x4c35d0.cpp"
#include "effMisc_00357e30_0x357e30.cpp"
#include "librwcore_baframe_004cb7f0_0x4cb7f0.cpp"
#include "librwcore_basync_004cf3b0_0x4cf3b0.cpp"
#include "librwcore_basync_004cf4c0_0x4cf4c0.cpp"
#include "RwMatrixTransform_0x4c3760.cpp"
#include "mdlEffect_003322b0_0x3322b0.cpp"
#include "mdlEffect_003322f0_0x3322f0.cpp"
#include "mdlEffect_0034d0d0_0x34d0d0.cpp"
#include "mdlEffect_0034d3a0_0x34d3a0.cpp"
#include "mdlEffect_0034dc00_0x34dc00.cpp"

#include "../p3fes_native_effects.cpp"
#include "p3fes_guest_test.h"

using namespace p3fes_native_effects;

namespace p3fes_native_frame_cuts
{
bool setStateNow(uint8_t *, uint32_t, uint32_t) { return false; }
bool setSkyStateNow(uint8_t *, uint32_t, uint32_t) { return false; }
}
void sinf_0x52e878(uint8_t *, R5900Context *c, PS2Runtime *) { c->f[0] = std::sin(c->f[12]); c->pc = getRegU32(c, 31); }
void cosf_0x52e6d8(uint8_t *, R5900Context *c, PS2Runtime *) { c->f[0] = std::cos(c->f[12]); c->pc = getRegU32(c, 31); }

void librwcore_babinmtx_004c1c50_0x4c1c50(uint8_t *, R5900Context *, PS2Runtime *) { std::printf("not for these calls\n"); std::exit(1); }
void librwcore_babinmtx_004c1d10_0x4c1d10(uint8_t *, R5900Context *, PS2Runtime *) { std::printf("not for these calls\n"); std::exit(1); }

constexpr uint32_t kArea = 0x500000u, kEnd = 0x520000u, kEffect = kArea, kEmitter = kArea + 0x100u, kPlace = kArea + 0x140u, kClump = kArea + 0x200u,
                   kFrame = kArea + 0x300u, kAtomics = kArea + 0x400u, kParticles = kArea + 0x4000u, kOwn = kArea + 0x8000u, kChildren = kArea + 0x2000u, kGlobals = 0x960120u;

// What a drawn part sees: its place in the world without the unused fourth words, the flags and the colours
void drawn(uint8_t *ram, uint32_t atomic)
{
    const uint32_t frame = at32(ram, atomic + 4u), geometry = at32(ram, atomic + 0x18u), list = at32(ram, geometry + 0x20u);
    if (g_quiet)
        return;
    g_log.push_back(atomic);
    for (uint32_t base : {0x10u, 0x50u})
        for (uint32_t i = 0; i < 16u; ++i)
            if (i % 4u != 3u || i == 3u)
                g_log.push_back(at32(ram, frame + base + 4u * i));
    g_log.push_back(at32(ram, frame));
    for (uint32_t i = 0; i < at32(ram, geometry + 0x24u); ++i)
        g_log.push_back(at32(ram, at32(ram, list + 4u * i) + 4u));
}
void atomicRender(uint8_t *ram, R5900Context *c, PS2Runtime *) // stands for RpAtomicDefaultRender
{
    const uint32_t atomic = getRegU32(c, 4);
    drawn(ram, atomic);
    back(c, atomic);
}
bool g_mayDraw = true;
bool drawNow(uint8_t *ram, uint32_t atomic, R5900Context *, PS2Runtime *)
{
    if (atomic != 0u && g_mayDraw)
        drawn(ram, atomic);
    return g_mayDraw;
}

int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    g_code = {
        {0x4916D0u, &RpClumpForAllAtomics_0x4916d0}, {0x491630u, &RpClumpRender_0x491630}, {0x4CB2F0u, &RwFrameGetLTM_0x4cb2f0},
        {0x4C2F30u, &RwMatrixMultiply_0x4c2f30}, {0x4C31B0u, &RwMatrixRotate_0x4c31b0}, {0x4C2FC0u, &RwMatrixRotateOneMinusCosineSine_0x4c2fc0},
        {0x4C33D0u, &RwMatrixScale_0x4c33d0}, {0x4C35D0u, &RwMatrixTranslate_0x4c35d0}, {0x357E30u, &effMisc_00357e30_0x357e30},
        {0x4CB7F0u, &librwcore_baframe_004cb7f0_0x4cb7f0}, {0x4CF3B0u, &librwcore_basync_004cf3b0_0x4cf3b0}, {0x4CF4C0u, &librwcore_basync_004cf4c0_0x4cf4c0},
        {0x4C3760u, &RwMatrixTransform_0x4c3760}, {0x3322B0u, &mdlEffect_003322b0_0x3322b0}, {0x3322F0u, &mdlEffect_003322f0_0x3322f0},
        {0x34D0D0u, &mdlEffect_0034d0d0_0x34d0d0}, {0x34D3A0u, &mdlEffect_0034d3a0_0x34d3a0}, {0x34DC00u, &mdlEffect_0034dc00_0x34dc00},
    };
    for (const auto &[address, code] : g_code)
        slot(address) = code;
    slot(0x52E878u) = &sinf_0x52e878;
    slot(0x52E6D8u) = &cosf_0x52e6d8;
    slot(0x490860u) = &atomicRender;
    Dice dice(34);
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    uint8_t *ram = a.data();
    constexpr uint32_t gp = kTestGp;
    R5900Context probe = dice.context(kClumps, {kEffect});
    g_origClumps = &mdlEffect_0034dc00_0x34dc00;
    g_mode = Mode::On;
    {
        Env env{ram, &runtime, &probe, Mem{ram, nullptr}};
        env.gp = gp;
        env.sp = kStackTop;
        probeSin(env);
        probeCos(env);
        CHECK(g_sinMode == 1 && g_cosMode == 1);
    }
    const auto make = [&](bool plain) {
        for (uint32_t i = kArea; i < kEnd; i += 4u)
            set32(ram, i, dice.any());
        setReal(ram, gp - 0x7DE8u, 1.0f / 255.0f);
        setReal(ram, gp - 0x7F30u, plain ? 1.0f : dice.between(0.5f, 60.0f));
        for (uint32_t k = 0; k < 3u; ++k)
            setReal(ram, 0x69C4E0u + 4u * k, plain ? 1.0f : dice.between(0.5f, 2.0f));
        const uint32_t count = plain ? 100u : dice.pick(30), atoms = plain ? 1u : dice.pick(4);
        set32(ram, kEffect + 4u, dice.any());
        setReal(ram, kEffect + 8u, dice.pick(4) ? dice.between(0.5f, 3.0f) : 0.0f);
        set32(ram, kEffect + 0xCu, (dice.any() & 0xFFFF0000u) | (plain || dice.pick(20) ? 3u : dice.pick(6)));
        setReal(ram, kEffect + 0x2Cu, dice.between(-0.1f, 0.1f));
        set32(ram, kEffect + 0x30u, dice.pick(2) ? 0u : dice.any());
        set32(ram, kEffect + 0x38u, dice.pick(3) ? 6u * (1u + dice.pick(20)) : dice.pick(9));
        set32(ram, kEffect + 0x54u, kClump);
        set32(ram, kEffect + 0x58u, kEmitter);
        set32(ram, kEffect + 0x5Cu, kOwn);
        set32(ram, kEmitter + 8u, count);
        set32(ram, kEmitter + 0xCu, plain ? 0u : dice.any());
        set32(ram, kEmitter + 0x10u, plain || dice.pick(15) ? 7u : 0u);
        set32(ram, kEmitter + 0x18u, kParticles);
        set32(ram, kEmitter + 0x20u, kPlace);
        for (uint32_t k = 0; k < 8u; ++k)
            setReal(ram, kPlace + 4u * k, k < 4u ? dice.between(-500.0f, 500.0f) : dice.between(-0.7f, 0.7f));
        for (uint32_t i = 0; i < count; ++i)
        {
            const uint32_t p = kParticles + 0x20u * i, o = kOwn + 0x18u * i;
            for (uint32_t k = 0; k < 4u; ++k)
                setReal(ram, p + 4u * k, dice.between(-900.0f, 900.0f));
            set32(ram, p + 0x10u, plain || dice.pick(5) ? dice.pick(200) : 0xFFFFFFFFu);
            setReal(ram, p + 0x18u, dice.between(0.0f, 4.0f));
            for (uint32_t k = 0; k < 3u; ++k)
                setReal(ram, o + 4u * k, dice.pick(30) ? dice.between(-1.0f, 1.0f) : 0.0f);
            setReal(ram, o + 0xCu, dice.between(-360.0f, 360.0f));
            setReal(ram, o + 0x10u, dice.between(-1.0f, 5.0f));
            ram[o + 0x14u] = plain || dice.pick(3) ? 0xFFu : static_cast<uint8_t>(dice.pick(6));
            if (!plain && dice.pick(200) == 0u) // numbers the quick ways refuse
                set32(ram, (dice.pick(2) ? p : o) + 4u * dice.pick(4), dice.any());
        }
        // frames below the root: each below the root or an earlier one
        const uint32_t children = plain ? 1u : dice.pick(3) ? dice.pick(5) : dice.pick(11); // more than 8: the guest draws
        set32(ram, kFrame + 0x98u, 0u);
        for (uint32_t i = 0; i < children; ++i)
        {
            const uint32_t child = kChildren + 0x100u * i, parent = i == 0u || dice.pick(2) ? kFrame : kChildren + 0x100u * dice.pick(i);
            for (uint32_t base : {0x10u, 0x50u})
                for (uint32_t k = 0; k < 16u; ++k)
                    if (k != 3u)
                        setReal(ram, child + base + 4u * k, plain ? (k % 5u == 0u ? 1.0f : 0.0f) : dice.between(-2.0f, 2.0f));
            ram[child + 3u] = static_cast<uint8_t>(dice.pick(3) ? 0u : dice.pick(16));
            set32(ram, child + 4u, parent);
            set32(ram, child + 0x98u, 0u);
            set32(ram, child + 0x9Cu, at32(ram, parent + 0x98u));
            set32(ram, child + 0xA0u, kFrame);
            set32(ram, parent + 0x98u, child);
            if (!plain && dice.pick(60) == 0u) // numbers the quick multiplication refuses
                set32(ram, child + 0x10u + 4u * dice.pick(16), dice.any());
        }
        uint32_t before = kClump + 8u;
        for (uint32_t i = 0; i < atoms; ++i)
        {
            const uint32_t atomic = kAtomics + 0x400u * i, geometry = atomic + 0x100u, list = atomic + 0x200u, materials = dice.pick(4);
            set32(ram, before, atomic + 0x40u);
            before = atomic + 0x40u;
            ram[atomic + 2u] = static_cast<uint8_t>(plain || dice.pick(5) ? 4u : 0u);
            set32(ram, atomic + 4u, children == 0u ? kFrame : plain ? kChildren : dice.pick(4) ? kChildren + 0x100u * dice.pick(children) : kFrame);
            set32(ram, atomic + 0x18u, geometry);
            set32(ram, atomic + 0x48u, 0x490860u);
            set32(ram, geometry + 0x20u, list);
            set32(ram, geometry + 0x24u, materials);
            for (uint32_t k = 0; k < materials; ++k)
                set32(ram, list + 4u * k, atomic + 0x300u + 0x20u * k);
        }
        set32(ram, before, kClump + 8u);
        set32(ram, kClump + 4u, kFrame);
        ram[kFrame + 3u] = static_cast<uint8_t>(dice.pick(16));
        set32(ram, kFrame + 0xA0u, kFrame);
        // the list of moved frames: empty, or with one other frame in it
        const uint32_t other = kArea + 0x3F00u;
        set32(ram, 0x96012Cu, dice.pick(2) ? 0x96012Cu : other);
        set32(ram, 0x960130u, dice.pick(2) ? 0x96012Cu : other);
        if ((ram[kFrame + 3u] & 3u) != 0u) // already in it
        {
            set32(ram, kFrame + 8u, 0x96012Cu);
            set32(ram, kFrame + 0xCu, 0x96012Cu);
        }
    };
    const auto pads = [](uint8_t *memory) { // words RenderWare never reads
        for (uint32_t base : {0x10u, 0x50u})
            for (uint32_t i : {7u, 11u, 15u})
                for (uint32_t k = 0; k < 11u; ++k)
                    set32(memory, (k == 0u ? kFrame : kChildren + 0x100u * (k - 1u)) + base + 4u * i, 0u);
    };
    b = a;
    unsigned long long logged = 0u;
    for (g_round = 0; g_round < 20000; ++g_round)
    {
        make(g_round % 50 == 0);
        g_waits = dice.pick(3) == 0u;
        g_mayDraw = !g_waits && dice.pick(4) != 0u;
        setAtomicDrawer(dice.pick(10) ? &atomicRender : nullptr, &drawNow);
        g_count = dice.pick(17);
        const uint32_t count = g_count;
        std::memcpy(b.data() + kArea, ram + kArea, kEnd - kArea);
        std::memcpy(b.data() + gp - 0x8000u, ram + gp - 0x8000u, 0x8000u);
        std::memcpy(b.data() + 0x69C400u, ram + 0x69C400u, 0x200u);
        std::memcpy(b.data() + kGlobals, ram + kGlobals, 0x40u);
        std::memcpy(b.data() + kStackTop - 0x2000u, ram + kStackTop - 0x2000u, 0x2000u);
        const R5900Context start = dice.context(kClumps, {kEffect});
        R5900Context x = start, y = start;
        runToEnd(ram, x, &runtime, &mdlEffect_0034dc00_0x34dc00);
        const auto log = g_log;
        logged += log.size();
        g_count = count;
        runToEnd(b.data(), y, &runtime, &clumpsHook);
        CHECK(sameLog(log, g_log));
        CHECK(sameSaved(x, y));
        CHECK(x.fcr31 == y.fcr31);
        pads(ram);
        pads(b.data());
        const uint32_t sp = getRegU32(&start, 29);
        CHECK(sameMemory(a, b, kArea, kEnd, sp) && sameMemory(a, b, 0x69C400u, 0x69C600u, sp) && sameMemory(a, b, kGlobals, kGlobals + 0x40u, sp) &&
              sameMemory(a, b, gp - 0x8000u, gp, sp));
        if (g_round % 2000 == 1999)
            CHECK(sameMemory(a, b, 0u, PS2_RAM_SIZE, sp));
    }
    std::printf("PASS: words written down %llu, waits %u; native effects %llu, models %llu, drawn by the guest %llu, handed back %llu\n", logged, g_waited, g_clumpEffects,
                g_clumpsDrawn, g_clumpsByGuest, g_clumpsHandedBack);
    g_waits = false;
    g_quiet = true;
    g_mayDraw = true;
    setAtomicDrawer(&atomicRender, &drawNow);
    make(true);
    const R5900Context start = dice.context(kClumps, {kEffect});
    double took[2];
    for (int on = 0; on < 2; ++on)
    {
        const auto t = std::chrono::steady_clock::now();
        for (int i = 0; i < 2000; ++i)
        {
            R5900Context c = start;
            (on ? &clumpsHook : &mdlEffect_0034dc00_0x34dc00)(ram, &c, &runtime);
        }
        took[on] = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t).count() / 2000 / 100;
    }
    std::printf("native effects %llu, handed back %llu, drawn by the guest %llu\n", g_clumpEffects, g_clumpsHandedBack, g_clumpsByGuest);
    std::printf("one model: guest %.3f us, native %.3f us (this machine)\n", took[0], took[1]);
}
