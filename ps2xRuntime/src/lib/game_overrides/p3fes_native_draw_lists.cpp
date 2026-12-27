#include "p3fes_native_draw_lists.h"
#include "p3fes_native_frame_cuts.h"
#include "p3fes_native_user_data.h"
#include "p3fes_native_visibility.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace p3fes_native_draw_lists
{
namespace
{
using U = uint32_t;
using Fn = PS2Runtime::RecompiledFunction;
constexpr U kSolid = 0x1A7B50u, kMiddle = 0x1A7FC0u, kClear = 0x1A8140u, kGp = 0x7D2CF0u;
constexpr U kSphere = 0x4912B0u, kFrustum = 0x4C9DF0u, kSkyState = 0x4D7F60u, kFade = 0x1A7910u, kForAllMaterials = 0x4932C0u;
constexpr U kIsOpaque = 0x1A74B0u, kPutOff = 0x1A8920u, kLater = 0x8668F0u;
constexpr U kCamera = 0x960070u, kSetState = 0x960090u; // RenderWare's globals: current camera, function that sets a state
Fn g_solid, g_middle, g_clear;
bool g_enabled = true;
unsigned long long g_calls, g_drawn, g_statesAsked, g_statesSet;

U word(const uint8_t *ram, U a) { U v; std::memcpy(&v, ram + (a & PS2_RAM_MASK & ~3u), 4u); return v; }
float real(const uint8_t *ram, U a) { float v; std::memcpy(&v, ram + (a & PS2_RAM_MASK & ~3u), 4u); return v; }
void put(uint8_t *ram, U a, U v) { std::memcpy(ram + (a & PS2_RAM_MASK & ~3u), &v, 4u); }

// A part in a list: +0 atomic, +4 1 = without fog, +8 kind, +0xC four colour factors (the last one, +0x18, is how solid it
// is), +0x28 next.
struct Walk
{
    uint8_t *ram;
    R5900Context *ctx;
    PS2Runtime *runtime;
    U stack, frame;
    bool all; // also depth test and depth writing
    U waiting = 0u, test = 0u, write = 0u, blend = 0u, alpha = 0u; // states not set yet, one bit each

    // Calls guest code at `target` as the instruction at `at` does. False: it has to wait, the guest goes on by itself at
    // at + 8, for which the registers and the stack are as the guest code keeps them.
    bool call(U target, U at)
    {
        SET_GPR_U32(ctx, 31, at + 8u);
        return runtime->dispatchGuestBranch(ram, ctx, target, at, at + 8u, PS2Runtime::GuestBranchKind::IndirectCall, "JALR");
    }
    bool state(U id, U value, U at)
    {
        if (p3fes_native_frame_cuts::setStateNow(ram, id, value))
            return true;
        SET_GPR_U32(ctx, 4, id);
        SET_GPR_U32(ctx, 5, value);
        return call(word(ram, kSetState), at);
    }
    bool skyState(U id, U value, U at)
    {
        if (p3fes_native_frame_cuts::setSkyStateNow(ram, id, value))
            return true;
        SET_GPR_U32(ctx, 4, id);
        SET_GPR_U32(ctx, 5, value);
        return call(kSkyState, at);
    }
    void depth(U writing)
    {
        if (!all)
            return;
        test = 1u, write = writing, waiting |= 3u;
        g_statesAsked += 2u;
    }
    void sky(U blendTo, U alphaTo)
    {
        blend = blendTo, alpha = alphaTo, waiting |= 12u;
        g_statesAsked += 2u;
    }
    bool flush(U at)
    {
        const U now = waiting;
        waiting = 0u;
        g_statesSet += __builtin_popcount(now);
        return (!(now & 1u) || state(6u, test, at)) && (!(now & 2u) || state(8u, write, at)) && (!(now & 4u) || skyState(2u, blend, at)) &&
               (!(now & 8u) || skyState(3u, alpha, at));
    }
    // 1 the camera sees it, 0 not, -1 the guest goes on by itself. `at`: the guest's lines that ask.
    int seen(U part, U at)
    {
        const U atomic = word(ram, part);
        if (const int answer = p3fes_native_visibility::seen(ram, word(ram, kCamera), atomic); answer >= 0)
            return answer != 0;
        if (!flush(at + 4u)) // the guest may wait in there
            return -1;
        SET_GPR_U32(ctx, 4, atomic);
        if (!call(kSphere, at + 4u))
            return -1;
        SET_GPR_U32(ctx, 5, getRegU32(ctx, 2));
        SET_GPR_U32(ctx, 4, word(ram, kCamera));
        if (!call(kFrustum, at + 0x18u))
            return -1;
        return getRegU32(ctx, 2) != 0u;
    }
    bool draw(U part, U at)
    {
        ++g_drawn;
        const U atomic = word(ram, part);
        SET_GPR_U32(ctx, 4, atomic);
        return call(word(ram, atomic + 0x48u), at);
    }
    // The four lists without a condition. False: the guest goes on by itself.
    bool plain(U list, U offset, U reg, U gate, U at)
    {
        for (U part = word(ram, list + offset); part != 0u; part = word(ram, part + 0x28u))
        {
            SET_GPR_U32(ctx, reg, part);
            if (!one(part, gate, at))
                return false;
        }
        return true;
    }
    bool one(U part, U gate, U at)
    {
        const int visible = seen(part, at);
        if (visible <= 0)
            return visible == 0;
        const bool draws = word(ram, kGp - gate) == 1u;
        if (!draws && word(ram, part + 4u) != 1u)
            return true;
        if (!flush(at + 0x48u) || (word(ram, part + 4u) == 1u && !state(14u, 0u, at + 0x48u)) || (draws && !draw(part, at + 0x68u)))
            return false;
        return word(ram, part + 4u) != 1u || state(14u, 1u, at + 0x8Cu);
    }
    // Parts that let something through: the half solid ones are put off, to be drawn sorted.
    bool clear(U list, U offset, U gate, U at, U putOff, U drawAt, U fogAt)
    {
        for (U part = word(ram, list + offset); part != 0u; part = word(ram, part + 0x28u))
        {
            SET_GPR_U32(ctx, 17, part);
            const int visible = seen(part, at);
            if (visible < 0)
                return false;
            if (visible == 0)
                continue;
            const bool draws = word(ram, kGp - gate) == 1u;
            if (!flush(at + 0x48u) || (word(ram, part + 4u) == 1u && !state(14u, 0u, at + 0x48u)))
                return false;
            if (word(ram, part + 8u) == 1u && halfSolid(part))
            {
                if (draws && !later(part, putOff))
                    return false;
            }
            else if (draws && !draw(part, drawAt))
                return false;
            if (word(ram, part + 4u) == 1u && !state(14u, 1u, fogAt))
                return false;
        }
        return true;
    }
    bool halfSolid(U part) const
    {
        const float solid = real(ram, part + 0x18u);
        return FPU_C_OLT_S(solid, 1.0f) && !FPU_C_OLE_S(solid, 0.0f);
    }
    bool later(U part, U at)
    {
        SET_GPR_U32(ctx, 4, kLater);
        SET_GPR_U32(ctx, 5, part);
        return call(kPutOff, at);
    }
    // Asks whether any material of the part is opaque. The answer lands at `flag`, on the guest's stack.
    bool opaque(U geometry, U flag, U at)
    {
        if (const int answer = p3fes_native_user_data::anyOpaque(ram, geometry); answer >= 0)
        {
            put(ram, flag, static_cast<U>(answer));
            return true;
        }
        if (!flush(at))
            return false;
        SET_GPR_U32(ctx, 4, geometry);
        SET_GPR_U32(ctx, 5, kIsOpaque);
        SET_GPR_U32(ctx, 6, flag);
        return call(kForAllMaterials, at);
    }

    void enter(U size, U returnAt, U registers)
    {
        frame = getRegU32(ctx, 29) - size;
        std::memcpy(ram + frame + returnAt, &ctx->r[31], 8u);
        for (U i = 0u; i < registers; ++i)
            std::memcpy(ram + frame + 16u * i, &ctx->r[16u + i], 16u);
        stack = size;
        SET_GPR_U32(ctx, 29, frame);
    }
    void leave(U returnAt, U registers)
    {
        for (U i = 0u; i < registers; ++i)
            std::memcpy(&ctx->r[16u + i], ram + frame + 16u * i, 16u);
        uint64_t back;
        std::memcpy(&back, ram + frame + returnAt, 8u);
        SET_GPR_U64(ctx, 31, back);
        SET_GPR_U32(ctx, 29, frame + stack);
        ctx->pc = static_cast<U>(back);
    }
};

bool usable(const R5900Context *ctx, U entry)
{
    const U sp = getRegU32(ctx, 29), list = getRegU32(ctx, 4);
    return g_enabled && ctx->pc == entry && getRegU32(ctx, 28) == kGp && list != 0u && list % 4u == 0u && list < PS2_RAM_SIZE - 0x40u &&
           sp % 16u == 0u && sp > 0x2000u && sp < PS2_RAM_SIZE;
}

void solidHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (!usable(ctx, kSolid))
        return g_solid(ram, ctx, runtime);
    ++g_calls;
    const U list = getRegU32(ctx, 4), mode = getRegU32(ctx, 5);
    Walk walk{ram, ctx, runtime, 0u, 0u, mode == 1u};
    walk.enter(0x60u, 0x40u, 4u);
    SET_GPR_U32(ctx, 18, list);
    ctx->r[17] = ctx->r[5];

    walk.depth(1u);
    walk.sky(0x44u, 0x717FBu);
    if (!walk.plain(list, 8u, 16u, 0x6B0Cu, 0x1A7BE0u))
        return;
    for (U part = word(ram, list + 0x14u); part != 0u; part = word(ram, part + 0x28u))
    {
        SET_GPR_U32(ctx, 16, part);
        const U flag = walk.frame + 0x5Cu, atomic = word(ram, part), geometry = word(ram, atomic + 0x18u);
        put(ram, flag, 0u);
        SET_GPR_U32(ctx, 19, geometry);
        if (geometry == 0u)
            continue;
        SET_GPR_U32(ctx, 4, atomic);
        SET_GPR_U32(ctx, 5, part + 0xCu);
        if (!p3fes_native_user_data::fadeColours(ram, ctx))
        {
            if (!walk.flush(0x1A7CA4u))
                return;
            SET_GPR_U32(ctx, 4, atomic);
            SET_GPR_U32(ctx, 5, part + 0xCu);
            if (!walk.call(kFade, 0x1A7CA4u))
                return;
        }
        if (!walk.opaque(geometry, flag, 0x1A7CBCu))
            return;
        if (FPU_C_OLT_S(real(ram, part + 0x18u), 1.0f) || word(ram, flag) != 1u)
            continue;
        if (!walk.one(part, 0x6B0Cu, 0x1A7CF0u))
            return;
    }
    walk.depth(0u);
    walk.sky(0x44u, 0x717FBu);
    if (!walk.plain(list, 0x18u, 16u, 0x6AFCu, 0x1A7DF8u))
        return;
    walk.depth(1u);
    walk.sky(0x44u, 0x715FBu);
    if (!walk.plain(list, 0x1Cu, 16u, 0x6AF8u, 0x1A7F00u) || !walk.flush(0x1A7EECu))
        return;
    walk.leave(0x40u, 4u);
}

void middleHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (!usable(ctx, kMiddle))
        return g_middle(ram, ctx, runtime);
    ++g_calls;
    const U list = getRegU32(ctx, 4);
    Walk walk{ram, ctx, runtime, 0u, 0u, getRegU32(ctx, 5) == 1u};
    walk.enter(0x40u, 0x20u, 2u);
    walk.depth(0u);
    walk.sky(0x44u, 0x717FBu);
    for (U part = word(ram, list + 0x20u); part != 0u; part = word(ram, part + 0x28u))
    {
        SET_GPR_U32(ctx, 16, part);
        const U flag = walk.frame + 0x3Cu, geometry = word(ram, word(ram, part) + 0x18u);
        put(ram, flag, 0u);
        if (geometry == 0u)
            continue;
        if (!walk.opaque(geometry, flag, 0x1A8068u))
            return;
        if (word(ram, flag) == 0u && !walk.one(part, 0x6AF4u, 0x1A807Cu))
            return;
    }
    if (walk.flush(0x1A8034u))
        walk.leave(0x20u, 2u);
}

void clearHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (!usable(ctx, kClear))
        return g_clear(ram, ctx, runtime);
    ++g_calls;
    const U list = getRegU32(ctx, 4), mode = getRegU32(ctx, 5);
    Walk walk{ram, ctx, runtime, 0u, 0u, mode == 1u};
    walk.enter(0x50u, 0x30u, 3u);
    SET_GPR_U32(ctx, 16, list);
    ctx->r[18] = ctx->r[5];

    walk.depth(1u);
    walk.sky(0x44u, 0x715FBu);
    if (!walk.plain(list, 0xCu, 17u, 0x6B08u, 0x1A81CCu))
        return;
    walk.sky(0x44u, word(ram, kGp - 0x4B98u) == 1u ? 0x707FDu : 0x735FBu);
    if (!walk.plain(list, 0x10u, 17u, 0x6B04u, 0x1A82D8u))
        return;
    walk.depth(0u);
    walk.sky(0x44u, 0x717FBu);
    for (U part = word(ram, list + 0x14u); part != 0u; part = word(ram, part + 0x28u))
    {
        SET_GPR_U32(ctx, 17, part);
        const U flag = walk.frame + 0x4Cu, geometry = word(ram, word(ram, part) + 0x18u);
        put(ram, flag, 0u);
        if (geometry == 0u)
            continue;
        if (!walk.opaque(geometry, flag, 0x1A8400u))
            return;
        if (word(ram, flag) != 0u)
            continue;
        const int visible = walk.seen(part, 0x1A8414u);
        if (visible < 0)
            return;
        if (visible == 0)
            continue;
        const bool draws = (word(ram, part + 8u) == 0u || FPU_C_EQ_S(1.0f, real(ram, part + 0x18u))) && word(ram, kGp - 0x6B00u) == 1u;
        if (!walk.flush(0x1A845Cu) || (word(ram, part + 4u) == 1u && !walk.state(14u, 0u, 0x1A845Cu)) || (draws && !walk.draw(part, 0x1A84A4u)) ||
            (word(ram, part + 4u) == 1u && !walk.state(14u, 1u, 0x1A84C8u)))
            return;
    }
    walk.depth(0u);
    walk.sky(0x42u, 0x71801u);
    if (!walk.clear(list, 0x28u, 0x6AECu, 0x1A8544u, 0x1A85ECu, 0x1A8614u, 0x1A8638u))
        return;
    walk.sky(0x48u, 0x71801u);
    if (!walk.clear(list, 0x24u, 0x6AF0u, 0x1A867Cu, 0x1A8724u, 0x1A874Cu, 0x1A8770u) || !walk.flush(0x1A8668u))
        return;
    for (U part = word(ram, list + 0x14u); part != 0u; part = word(ram, part + 0x28u))
    {
        SET_GPR_U32(ctx, 16, part);
        if (word(ram, part + 8u) == 1u && word(ram, kGp - 0x6B00u) == 1u && walk.halfSolid(part) && !walk.later(part, 0x1A87E8u))
            return;
    }
    walk.leave(0x30u, 3u);
}
}

bool install(PS2Runtime &runtime)
{
    if (const char *option = std::getenv("P3FES_NATIVE_DRAW_LISTS"); option && *option == '0')
        return false;
    const auto bind = [&](U address, Fn hook, Fn &original) {
        const Fn current = runtime.hasFunction(address) ? runtime.lookupFunction(address) : nullptr;
        if (!current || current == hook)
            return current != nullptr;
        original = current;
        return runtime.replaceFunction(address, hook);
    };
    const bool solid = bind(kSolid, &solidHook, g_solid), middle = bind(kMiddle, &middleHook, g_middle);
    return bind(kClear, &clearHook, g_clear) && solid && middle;
}

void setEnabled(bool enabled) { g_enabled = enabled; }

void logCounters()
{
    std::fprintf(stderr, "[p3fes-native-draw-lists] calls=%llu drawn=%llu states asked for=%llu set=%llu\n", g_calls, g_drawn, g_statesAsked, g_statesSet);
}
}
