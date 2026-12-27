// Standalone differential test. Build with native runtime includes, the
// generated directory on the include path and libps2runtime, without NDEBUG.
#include "../src/lib/game_overrides/p3fes_native_frame_cuts.cpp"
#include <cassert>
#include <random>
#include <memory>

// Fixtures have an open packet. No flush, external dispatch or DMA expected.
#undef PS2_CALL_DIRECT
#define PS2_CALL_DIRECT(sym, target, source, ret) do { \
    if ((target) != 0x4d59d0u) std::abort(); \
    librwcore_palquant_004d59d0_0x4d59d0(rdram, ctx, runtime); \
    assert(ctx->pc == (ret)); } while (0)
#include "librwcore_palquant_004d59d0_0x4d59d0.cpp"
#include "RpSkyRenderStateSet_0x4d7f60.cpp"
#include "_rwSkySetRenderState_0x4d6b90.cpp"

int main()
{
    using namespace p3fes_native_frame_cuts;
    auto runtime = std::make_unique<PS2Runtime>();
    if (!runtime->memory().initialize()) return 2;
    auto *spr = runtime->memory().getScratchpad();
    std::vector<uint8_t> storage(PS2_RAM_SIZE), reference(PS2_RAM_SIZE);
    auto *ram = storage.data(), *ref = reference.data();
    constexpr uint32_t gp = kRwGpAddress, buf = 0x1200000, ptr = 0x100000;
    g_packetMode = g_rsMode = Mode::On;
    g_rpOriginal = RpSkyRenderStateSet_0x4d7f60;
    g_rsOriginal = _rwSkySetRenderState_0x4d6b90;
    const unsigned factors[] = {1,2,5,6,7,8};
    for (unsigned i = 0; i < 6; ++i)
    {
        w32(ram, 0x7bcc90 + factors[i]*4, 0x4d727c + 12*i);
        w32(ram, 0x7bcc60 + factors[i]*4, 0x4d7398 + 12*i);
    }
    for (unsigned i : {2,6,7,8,9,12,14,15,16,20}) g_rsDroppable |= 1ull << i;
    for (Mode mode : {Mode::On, Mode::Verify})
    {
        g_rpMode = g_rsFast = mode;
        std::mt19937 rng(7);
        std::memset(g_rsKnown, 0, sizeof(g_rsKnown));
        for (unsigned i = 0; i < 12064; ++i)
        {
            const bool rp = i < 6000;
            const unsigned s = rp ? i % 7 : i < 11000 ? 6 : i < 12000 ? 10 + (i & 1) : i-12000;
            uint32_t value = rng();
            if (rp)
            {
                if (s == 1 && i%3 != 0) value = i%3 == 1 ? 0 : 0x55555555;
                if (s == 4 || s == 5) value = ptr;
                w32(ram, ptr, s == 4 ? rng() : rng()%10);
                w32(ram, gp-0x4228, i%5);
                w32(ram, gp-0x42b0, rng());
                w32(ram, gp-0x42ac, rng());
            }
            else if (s == 6) value = (i/5)&1;
            else if (s == 10 || s == 11)
            {
                unsigned src = (i/2)%6, dst = (i/12)%6;
                value = factors[s == 10 ? src : dst];
                w32(ram, kRsBlendSrc, src);
                w32(ram, kRsBlendDst, dst);
                w32(ram, kRsBlendTable + dst*24 + src*4, rng() & 255);
            }
            else value = s == 1 ? 0 : (s == 9 || s == 29) ? 99 : 1;
            w32(ram, gp-0x433c, 0x80001101);
            const bool scratch = rp && (i%4 >= 2);
            const uint32_t cursor = scratch ? PS2_SCRATCHPAD_BASE + (i%2)*8192 :
                                    (i%2 ? buf | 0x20000000u : buf);
            w32(ram, gp-0x42e4, cursor);
            w32(ram, gp-0x42e8, buf);
            w32(ram, gp-0x431c, buf+8192);
            w32(ram, kCursor, cursor);
            std::memset(ram+buf, 0, 128);
            std::memcpy(ref+gp-0x5000, ram+gp-0x5000, 0x1000);
            std::memcpy(ref+buf, ram+buf, 128);
            std::memcpy(ref+0x7bcc60, ram+0x7bcc60, 128);
            std::memcpy(ref+kRsBlendTable, ram+kRsBlendTable, 144);
            w32(ref, ptr, r32(ram, ptr));
            R5900Context c{};
            auto *ctx = &c;
            c.pc = rp ? kRpSet : kSkySetRenderState;
            SET_GPR_U64(ctx, 4, s);
            SET_GPR_U64(ctx, 5, value);
            SET_GPR_U64(ctx, 28, gp);
            SET_GPR_U64(ctx, 29, 0x1f00000);
            SET_GPR_U64(ctx, 31, 0x123400);
            auto expected = c;
            auto *packet = scratch ? spr + (i%2)*8192 : ram+buf;
            if (scratch) std::memset(packet, 0, 128);
            (rp ? g_rpOriginal : g_rsOriginal)(ref, &expected, runtime.get());
            if (scratch)
            {
                std::memcpy(ref+buf, packet, 128);
                std::memset(packet, 0, 128);
            }
            const auto dropped = g_rsDropped;
            (rp ? rpHook : renderStateHook)(ram, ctx, runtime.get());
            assert(c.pc == 0x123400 && c.pc == expected.pc);
            assert(GPR_U64(ctx, 2) == GPR_U64((&expected), 2));
            // Only the pre-existing device gate may omit packet bookkeeping.
            if (!rp && g_rsDropped != dropped)
                std::memcpy(ref+gp-0x4340, ram+gp-0x4340, 96);
            if (std::memcmp(ref+gp-0x5000, ram+gp-0x5000, 0x1000) ||
                (g_rsDropped == dropped && std::memcmp(ref+buf, packet, 128)))
            {
                std::fprintf(stderr, "mismatch i=%u s=%u v=%08x\n", i, s, value);
                return 1;
            }
        }
        std::printf("12064 calls, Rp native=%llu checked=%llu fallback=%llu dropped=%llu\n",
                    g_rpHit, g_rpOk, g_rpMiss, g_rsDropped);
        assert(!g_rpBad && !g_rpUnwound && !g_rsSameChanged[6]);
    }
    assert(g_rpHit > 5000 && g_rpOk == g_rpHit && g_rsDropped >= 4000);
}
