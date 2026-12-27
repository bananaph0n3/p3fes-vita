// Host test: outlines cut into triangles, against the generated code of 0x4B0FA0. Build as p3fes_native_frames_test.cpp says.
#include "../p3fes_native_shapes.cpp"
#include "librt2d_gstate_004b0360_0x4b0360.cpp"
#include "librt2d_gstate_004b0430_0x4b0430.cpp"
#include "librt2d_gstate_004b0560_0x4b0560.cpp"
#include "librt2danim_anim_004b08c0_0x4b08c0.cpp"
#include "librt2danim_anim_004b0b10_0x4b0b10.cpp"
#include "librt2danim_anim_004b0df0_0x4b0df0.cpp"
#include "librt2danim_anim_004b0fa0_0x4b0fa0.cpp"
#include "RwV2dNormalize_0x4c6b20.cpp"
#include "_rwSListGetArray_0x4c2090.cpp"
#include "p3fes_guest_test.h"
#include <cfenv>
#include <cmath>
using namespace p3fes_native_shapes;

// The free lists and the heap of RenderWare
std::vector<uint32_t> g_free;
void take(uint8_t *, R5900Context *c, PS2Runtime *) { const uint32_t p = g_free.back(); g_free.pop_back(); SET_GPR_U32(c, 2, p); c->pc = getRegU32(c, 31); }
void give(uint8_t *, R5900Context *c, PS2Runtime *) { g_free.push_back(getRegU32(c, 5)); c->pc = getRegU32(c, 31); }
void heap(uint8_t *, R5900Context *c, PS2Runtime *) { SET_GPR_U32(c, 2, 0x900000u); c->pc = getRegU32(c, 31); }
void unheap(uint8_t *, R5900Context *c, PS2Runtime *) { c->pc = getRegU32(c, 31); }
void size(uint8_t *ram, R5900Context *c, PS2Runtime *) { SET_GPR_U32(c, 2, at32(ram, getRegU32(c, 4) + 4u)); c->pc = getRegU32(c, 31); }
void nothing(uint8_t *, R5900Context *c, PS2Runtime *) { c->pc = getRegU32(c, 31); }
void librwcore_balist_004c2120_0x4c2120(uint8_t *ram, R5900Context *c, PS2Runtime *r) { size(ram, c, r); }
void librwcore_babinmtx_004c1d10_0x4c1d10(uint8_t *, R5900Context *c, PS2Runtime *) { c->pc = getRegU32(c, 31); }
void librwcore_babinmtx_004c1c50_0x4c1c50(uint8_t *, R5900Context *c, PS2Runtime *) { c->pc = getRegU32(c, 31); }

int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    g_code = {{0x4B0360u, &librt2d_gstate_004b0360_0x4b0360}, {0x4B0430u, &librt2d_gstate_004b0430_0x4b0430}, {0x4B0560u, &librt2d_gstate_004b0560_0x4b0560},
              {0x4B08C0u, &librt2danim_anim_004b08c0_0x4b08c0}, {0x4B0B10u, &librt2danim_anim_004b0b10_0x4b0b10}, {0x4B0DF0u, &librt2danim_anim_004b0df0_0x4b0df0},
              {0x4B0FA0u, &librt2danim_anim_004b0fa0_0x4b0fa0}, {0x4C6B20u, &RwV2dNormalize_0x4c6b20}, {0x4C2090u, &_rwSListGetArray_0x4c2090}};
    for (const auto &[address, code] : g_code)
        slot(address) = code;
    slot(0x4C2120u) = &size;
    slot(0x4C1D10u) = slot(0x4C1C50u) = &nothing;
    slot(0x300000u) = &take;
    slot(0x300010u) = &give;
    slot(0x300020u) = &heap;
    slot(0x300030u) = &unheap;
    for (const uint32_t at : {kCreate, kLoad})
        slot(at) = &nothing;
    CHECK(install(runtime));
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    uint8_t *ram = a.data();
    constexpr uint32_t list = 0x500000u, array = 0x500100u, points = 0x510000u, count = 0x500200u, indices = 0x600000u;
    set32(ram, 0x960188u, 0x300000u);
    set32(ram, 0x96018Cu, 0x300010u);
    set32(ram, 0x960178u, 0x300020u);
    set32(ram, 0x96017Cu, 0x300030u);
    unsigned long long triangles = 0u, full = 0u;
    for (const int mode : {FE_TONEAREST, FE_TOWARDZERO})
    {
        std::fesetround(mode);
        Dice dice(5);
        for (g_round = 0; g_round < 3000; ++g_round)
        {
            const uint32_t n = 3u + dice.pick(g_round % 50 == 0 ? 300u : 60u), kind = dice.pick(5u);
            for (uint32_t i = 0; i < n; ++i)
            {
                const float angle = (kind == 1 ? 1.0f : -1.0f) * 6.2831853f * static_cast<float>(i) / static_cast<float>(n);
                const float radius = kind == 0 ? 10.0f : kind == 2 ? (i % 2u ? 4.0f : 10.0f) : kind == 3 ? dice.between(3.0f, 10.0f) : 7.0f;
                float x = radius * std::cos(angle) + 100.0f, y = radius * std::sin(angle) * 0.6f + 50.0f;
                if (kind == 4) // steps with corners on one line
                    x = std::floor(x), y = std::floor(y * 0.5f);
                setReal(ram, points + i * 0x18u + 4u, x);
                setReal(ram, points + i * 0x18u + 8u, y);
            }
            const bool closed = dice.pick(2u) == 0u;
            set32(ram, list, closed ? array : points);
            set32(ram, list + 4u, closed ? 0xFFFFFFFFu : n + 1u);
            set32(ram, array, points);
            set32(ram, array + 4u, n + 1u);
            for (uint32_t i = 0; i < n * 3u + 8u; ++i)
                set32(ram, indices + 4u * i, 0xCDCDCDCDu);
            set32(ram, count, 0x77u);
            b = a;
            g_free.clear();
            for (uint32_t i = 0; i < 4000u; ++i)
                g_free.push_back(0x700000u + 0x20u * i);
            const R5900Context start = dice.context(kCut, {list, count, indices});
            R5900Context x = start, y = start;
            // the generated cutting may run astray or for ever on crossed outlines; those the native code leaves to it
            const unsigned long long cuts = g_cuts;
            cutHook(b.data(), &y, &runtime);
            if (g_cuts == cuts)
                continue;
            runToEnd(ram, x, &runtime, &librt2danim_anim_004b0fa0_0x4b0fa0);
            CHECK(g_free.size() == 4000u);
            CHECK(at32(ram, count) == at32(b.data(), count));
            CHECK(std::memcmp(ram + indices, b.data() + indices, n * 12u + 32u) == 0);
            CHECK(at32(ram, kOut) == at32(b.data(), kOut) && at32(ram, kOut + 4u) == at32(b.data(), kOut + 4u));
            CHECK(getRegU32(&x, 2) == getRegU32(&y, 2) && y.pc == kReturn && sameSaved(x, y));
            triangles += at32(ram, count);
            full += at32(ram, count) == n - 2u;
        }
    }
    CHECK(full > 1000u);
    std::printf("ok: %llu triangles, %llu shapes complete\n", triangles, full);
}
