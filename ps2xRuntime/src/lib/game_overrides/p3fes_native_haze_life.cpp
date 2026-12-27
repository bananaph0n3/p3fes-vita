#include "p3fes_native_haze_life.h"
#include "p3fes_guest_frame.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace p3fes_native_haze_life
{
namespace
{
using namespace p3fes_guest;
using Fn = PS2Runtime::RecompiledFunction;
constexpr U kEntry = 0x349450u, kGp = 0x7D2CF0u, kFabs = 0x52E118u;
constexpr Layout kLayout{0x70u, 0x50u, 0x10u, 4u, 0u, 1u};
Fn g_guest;
bool g_enabled = true;
unsigned long long g_calls, g_left, g_sprites, g_odd;

double wide(const uint8_t *ram, U a) { double v; std::memcpy(&v, ram + a, 8u); return v; }
bool ordinary(float v) { const U e = ps2FloatBits(v) & 0x7F800000u; return e != 0x7F800000u && (e != 0u || (ps2FloatBits(v) << 1u) == 0u); }

// The game asks 0x52E118 for the size of a double in $a0. The runtime has its own function there, which looks at a float in
// $f12 and leaves $v0 alone, so the sign stays. Whatever stands there is asked once, and this code does the same.
bool signGoes(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    static Fn asked = nullptr;
    static bool goes = false;
    const Fn now = runtime->hasFunction(kFabs) ? runtime->lookupFunction(kFabs) : nullptr;
    if (now != asked && now != nullptr)
    {
        R5900Context trial = *ctx;
        SET_GPR_U64(&trial, 4, 0xBFF0000000000000ull);
        SET_GPR_U64(&trial, 2, 0xBFF0000000000000ull);
        trial.pc = kFabs;
        now(ram, &trial, runtime);
        goes = GPR_U64((&trial), 2) == 0x3FF0000000000000ull;
        asked = now;
    }
    return goes;
}

// The game's library cuts off what does not fit, a processor rounds to nearest. After two steps in double precision both are
// within a few units of the last place, which only matters for the float if the bits it loses are nearly all 0 or all 1.
// False: they are, or it is no ordinary float.
bool cutOff(double exact, float &out)
{
    uint64_t bits;
    std::memcpy(&bits, &exact, 8u);
    constexpr uint64_t lost = 0x1FFFFFFFu, room = 64u;
    if ((bits & lost) < room || (bits & lost) > lost - room)
        return false;
    bits &= ~lost;
    std::memcpy(&exact, &bits, 8u);
    out = static_cast<float>(exact);
    return ordinary(out);
}

// False: the guest goes on by itself.
bool run(Guest &guest, U state, U sprites, U count, bool absolute)
{
    uint8_t *ram = guest.ram;
    R5900Context *ctx = guest.ctx;
    const double from = wide(ram, kGp - 0x7FF0u), times = wide(ram, kGp - 0x7FE8u);
    const float full = ctx->f[20];
    for (U i = 0u; i < count; ++i)
    {
        const U sprite = sprites + 0x34u * i;
        if (const U wait = word(ram, sprite); wait != 0u)
        {
            ram[sprite + 0xFu] = 0u;
            put(ram, sprite, wait - 1u);
            continue;
        }
        ++g_sprites;
        SET_GPR_U64(ctx, 17, i);
        SET_GPR_U32(ctx, 18, sprite);
        if (!FPU_C_OLE_S(real(ram, sprite + 4u), real(ram, kGp - 0x7E98u)) && !guest.call(0x349260u, 0x3494F0u, state, sprite))
            return false;
        const float age = real(ram, sprite + 4u);
        ctx->f[12] = age;
        if (!guest.call(0x52E878u, 0x3494FCu, state, sprite))
            return false;
        const double left = times * (from - (absolute ? std::fabs(static_cast<double>(age)) : static_cast<double>(age)));
        float share = 0.0f;
        if (!ordinary(age) || !cutOff(left, share))
        {
            ++g_odd;
            guest.goOn(g_guest, 0x349504u);
            return false;
        }
        put(ram, sprite + 0x18u, FPU_ADD_S(FPU_ADD_S(0.0f, 1.0f), FPU_MUL_S(real(ram, state + 0x18u), ctx->f[0])));
        const float strength = FPU_MUL_S(full, share);
        ram[sprite + 0xFu] = static_cast<uint8_t>(FPU_C_OLE_S(2147483648.0f, strength) ? FPU_CVT_W_S(FPU_SUB_S(strength, 2147483648.0f)) : FPU_CVT_W_S(strength));
        put(ram, sprite + 4u, FPU_ADD_S(age, real(ram, state + 8u)));
    }
    return true;
}

void hook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U state = getRegU32(ctx, 4), sprites = getRegU32(ctx, 5), sp = getRegU32(ctx, 29);
    if (!g_enabled || ctx->pc != kEntry || getRegU32(ctx, 28) != kGp || !inRam(state, 0x34u) || word(ram, state) > 1024u || !inRam(sprites, 0x34u * 1024u) ||
        sp % 16u != 0u || sp < 0x3000u || sp > PS2_RAM_SIZE || (state < sprites + 0x34u * 1024u && state + 0x34u > sprites))
    {
        g_left += ctx->pc == kEntry;
        return g_guest(ram, ctx, runtime);
    }
    ++g_calls;
    const bool absolute = signGoes(ram, ctx, runtime);
    const U count = word(ram, state), colour = word(ram, state + 0xCu);
    Frame frame(ram, ctx, kLayout);
    SET_GPR_U32(ctx, 16, count);
    SET_GPR_U32(ctx, 19, state);
    put(ram, frame.sp + 0x6Cu, colour);
    ctx->f[20] = static_cast<float>(colour >> 24u);
    Guest guest{ram, ctx, runtime};
    if (run(guest, state, sprites, count, absolute))
        frame.leave();
}
}

bool install(PS2Runtime &runtime)
{
    if (const char *option = std::getenv("P3FES_NATIVE_HAZE_LIFE"); option && *option == '0')
        return false;
    const Fn current = runtime.hasFunction(kEntry) ? runtime.lookupFunction(kEntry) : nullptr;
    if (!current || current == &hook)
        return current != nullptr;
    g_guest = current;
    return runtime.replaceFunction(kEntry, &hook);
}

void setEnabled(bool enabled) { g_enabled = enabled; }

void logCounters()
{
    std::fprintf(stderr, "[p3fes-native-haze-life] calls=%llu left to the guest=%llu sprites=%llu, in the middle to the guest=%llu\n", g_calls, g_left, g_sprites, g_odd);
}
}
