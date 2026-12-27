#include "p3fes_native_packets.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "../gs/gs_draw_control.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace p3fes_native_packets
{
namespace
{
using U = uint32_t;
using Fn = PS2Runtime::RecompiledFunction;
constexpr U kHandler = 0x4D4350u;
constexpr U kMoviePacket = 0x846F00u; // 0x191D70 puts a movie picture into graphics memory with this one packet
constexpr U kOwnGp = 0x4378u, kLast = 0x4354u, kNext = 0x4350u, kFlipPicture = 0x434Cu, kFlipHalf = 0x4348u, kFlipDue = 0x4344u,
            kUnderWay = 0x4340u, kFlipsLeft = 0x4360u; // all below $gp
Fn g_handler;
bool g_enabled = true;
U g_needed = 0u; // calls left that send the packets
unsigned long long g_calls, g_guestCalls, g_left, g_flips, g_counts, g_callbacks;

U word(const uint8_t *ram, U a) { U v; std::memcpy(&v, ram + a, 4u); return v; }
void put(uint8_t *ram, U a, U v) { std::memcpy(ram + a, &v, 4u); }
bool inRam(U a, U size) { return a >= 0x1000u && a % 4u == 0u && a <= PS2_RAM_SIZE - size; }

void callback(U function, U argument, uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U back = getRegU32(ctx, 31);
    SET_GPR_U32(ctx, 4, argument);
    ctx->pc = function;
    for (U n = 0u; n < 65536u; ++n)
    {
        runtime->lookupFunction(ctx->pc)(ram, ctx, runtime);
        if (ctx->pc == back || !runtime->hasFunction(ctx->pc))
            break;
    }
    SET_GPR_U32(ctx, 31, back);
    ctx->pc = kHandler;
}

void handlerHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U channel = getRegU32(ctx, 4), callerGp = getRegU32(ctx, 28);
    const bool interrupt = channel != 0xFFFFFFFFu;
    const bool send = g_needed != 0u;
    if (send && ctx->pc == kHandler)
        --g_needed;
    U gp = callerGp;
    if (ctx->pc != kHandler || !g_enabled || send || !ps2x::gs::primitiveRasterSuppressed() || !inRam(gp - kOwnGp, 64u) ||
        (interrupt && (gp = word(ram, gp - kOwnGp), !inRam(gp - kOwnGp, 64u))))
    {
        g_guestCalls += ctx->pc == kHandler;
        return g_handler(ram, ctx, runtime);
    }
    ++g_calls;
    const auto savedGp = ctx->r[28];
    if (interrupt)
        SET_GPR_U32(ctx, 28, gp);
    if ((channel == 1u || channel == 2u) && ram[gp - kUnderWay] != 0u)
        --ram[gp - kUnderWay];
    while (ram[gp - kUnderWay] == 0u && word(ram, gp - kNext) != word(ram, gp - kLast) && ram[gp - kFlipDue] == 0u)
    {
        const U entry = word(ram, gp - kNext);
        const bool movie = inRam(entry, 16u) && word(ram, entry + 4u) == kMoviePacket;
        if (movie)
            graphicsMemoryNeeded();
        if (movie || !inRam(entry, 16u))
        {
            // A movie, or not a list. The guest carries on from here with the same state.
            SET_GPR_S32(ctx, 4, interrupt ? 0 : -1); // 0: the count of transfers under way is done
            ctx->r[28] = savedGp;
            return g_handler(ram, ctx, runtime);
        }
        const U tag = word(ram, entry), value = word(ram, entry + 4u);
        U step = 8u;
        switch (tag & 0xFFu)
        {
        case 0x21u: // two transfers, two entries
            step = 16u;
            [[fallthrough]];
        case 0x01u:
        case 0x02u:
            ++g_left;
            break;
        case 0x40u:
        case 0x41u:
            ram[gp - kFlipHalf] = static_cast<uint8_t>(tag & 1u);
            ram[gp - kFlipDue] = 1u;
            put(ram, gp - kFlipPicture, value);
            --ram[gp - kFlipsLeft];
            ++g_flips;
            break;
        case 0x42u:
            if (value <= PS2_RAM_SIZE - 4u)
            {
                const U n = (tag & 0x0FFFF000u) >> 12u;
                put(ram, value, word(ram, value) - (n ? n : 1u));
            }
            ++g_counts;
            break;
        case 0x4Fu:
            callback(value, interrupt ? 1u : 0u, ram, ctx, runtime);
            ram[gp - kUnderWay] = getRegU32(ctx, 2) == 0u;
            ++g_callbacks;
            break;
        case 0x7Fu:
            put(ram, gp - kNext, value);
            continue;
        default:
            break;
        }
        put(ram, gp - kNext, word(ram, gp - kNext) + step);
    }
    if (interrupt)
    {
        ctx->r[28] = savedGp;
        ctx->cop0_status |= 0x10000u;
    }
    SET_GPR_S32(ctx, 2, -1);
    ctx->pc = getRegU32(ctx, 31);
}
}

bool cut() { return g_handler != nullptr && g_enabled && g_needed == 0u && ps2x::gs::primitiveRasterSuppressed(); }

bool renderState(uint8_t *ram, U state, U value, int &result)
{
    constexpr U gp = 0x7D2CF0u, flags = gp - 0x4F30u, source = gp - 0x4F28u, destination = gp - 0x4F24u, zbuf = gp - 0x42C0u,
                test = gp - 0x42B0u, fogColour = gp - 0x42A0u, clamp = gp - 0x4298u, tex1 = gp - 0x4290u, alpha = gp - 0x4288u,
                cull = gp - 0x4244u, vertexAlpha = gp - 0x423Cu, textureAlpha = gp - 0x4238u, fogTable = gp - 0x421Cu, prim = gp - 0x41FCu;
    const auto get = [&](U a) { uint64_t v; std::memcpy(&v, ram + a, 8u); return v; };
    // word = word without the bits `off`, with the bits `on`
    const auto change = [&](U a, uint64_t off, uint64_t on) {
        const uint64_t v = (get(a) & ~off) | on;
        std::memcpy(ram + a, &v, 8u);
    };
    // The guest's own jump table says which case a value is.
    const auto choose = [&](U table, U count, const U *targets, U targetCount) {
        const U target = value < count ? word(ram, table + 4u * value) : 0u;
        for (U i = 0u; i < targetCount; ++i)
            if (targets[i] == target)
                return static_cast<int>(i);
        return -1;
    };
    result = 1;
    switch (state)
    {
    case 1u:
        return false;
    case 2u: // both texture addresses: 1 wrap, 3 clamp
        if (value == 1u || value == 3u)
            change(clamp, ~0ull, value == 1u ? 0u : 5u);
        else
            result = 0;
        return true;
    case 3u:
    case 4u:
        if (value == 1u)
            change(clamp, state == 3u ? 3u : 12u, 0u);
        else if (value == 3u)
            change(clamp, 0u, state == 3u ? 1u : 4u);
        else
            result = 0;
        return true;
    case 5u:
        if (value != 0u)
            change(flags, 0x100u, 0u);
        else
            result = 0;
        return true;
    case 6u:
        change(test, 0x70000u, value != 0u ? 0x50000u : 0x30000u);
        return true;
    case 7u:
        if (value == 1u || value == 2u)
            change(flags, 8u, value == 1u ? 0u : 8u);
        else
            result = 0;
        return true;
    case 8u:
        change(zbuf, 1ull << 32u, value != 0u ? 0u : 1ull << 32u);
        if (value != 0u && !(get(test) & 0x10000u))
            change(test, 0x70000u, 0x30000u);
        return true;
    case 9u:
    {
        static constexpr U targets[]{0x4D7178u, 0x4D718Cu, 0x4D71A4u, 0x4D71BCu, 0x4D71D4u, 0x4D71ECu, 0x4D724Cu};
        static constexpr U bits[]{0u, 0x60u, 0x80u, 0x120u, 0xC0u, 0x160u};
        const int which = value >= 7u ? 6 : choose(0x7BCCC0u, 7u, targets, 7u);
        if (which < 0)
            return false;
        if (which == 6)
            result = 0;
        else
            change(tex1, 0x1E0u, bits[which]);
        return true;
    }
    case 10u:
    case 11u:
    {
        static constexpr U from[]{0x4D727Cu, 0x4D7288u, 0x4D7294u, 0x4D72A0u, 0x4D72ACu, 0x4D72B8u, 0x4D7368u};
        static constexpr U to[]{0x4D7398u, 0x4D73A4u, 0x4D73B0u, 0x4D73BCu, 0x4D73C8u, 0x4D73D4u, 0x4D7484u};
        const int which = value >= 9u ? 6 : choose(state == 10u ? 0x7BCC90u : 0x7BCC60u, 9u, state == 10u ? from : to, 7u);
        const U other = word(ram, state == 10u ? destination : source);
        if (which < 0 || other > 5u)
            return false;
        if (which == 6)
            return result = 0, true;
        put(ram, state == 10u ? source : destination, static_cast<U>(which));
        const U s = state == 10u ? static_cast<U>(which) : other, d = state == 10u ? other : static_cast<U>(which);
        const auto entry = static_cast<int32_t>(word(ram, 0x77EF80u + d * 24u + s * 4u));
        change(alpha, ~0ull, static_cast<uint64_t>(static_cast<int64_t>(entry)) | (entry >= 0 && s == 1u && d == 1u ? 0x80ull << 32u : 0u));
        result = entry >= 0;
        return true;
    }
    case 12u:
        put(ram, vertexAlpha, value != 0u);
        change(flags, 0x40u, value != 0u || word(ram, textureAlpha) != 0u ? 0x40u : 0u);
        return true;
    case 14u:
        change(flags, 0x20u, value != 0u ? 0x20u : 0u);
        ram[prim] = static_cast<uint8_t>((ram[prim] & 0xFEu) | (value != 0u));
        return true;
    case 15u:
        change(fogColour, ~0ull, ((value >> 16u) & 0xFFu) | (value & 0xFF00u) | ((value & 0xFFu) << 16u));
        return true;
    case 16u:
        if (value == 1u)
            put(ram, fogTable, 0x965610u);
        else
            result = 0;
        return true;
    case 20u:
        ram[prim] = static_cast<uint8_t>((ram[prim] & 0xDFu) | (value != 1u ? 0x20u : 0u));
        put(ram, cull, value);
        return true;
    case 29u:
    {
        static constexpr U targets[]{0x4D75FCu, 0x4D7614u, 0x4D762Cu, 0x4D7644u, 0x4D765Cu, 0x4D7674u, 0x4D768Cu, 0x4D76A4u, 0x4D7720u};
        static constexpr U bits[]{1u, 5u, 9u, 7u, 13u, 15u, 11u, 2u};
        const int which = value >= 9u ? 8 : choose(0x7BCC30u, 9u, targets, 9u);
        if (which < 0)
            return false;
        if (which == 8)
            result = 0;
        else
            change(test, bits[which] & 1u ? 0x300Fu : 0xFu, bits[which]);
        return true;
    }
    case 30u:
        if (value > 0xFFFFu)
            return false;
        change(test, 0xFF0u, static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(static_cast<float>(value) * 0.5019612312316895f)) << 4));
        return true;
    default:
        result = 0;
        return true;
    }
}

bool install(PS2Runtime &runtime)
{
    if (const char *option = std::getenv("P3FES_CUT_DMA"); option && *option == '0')
        return false;
    const Fn current = runtime.hasFunction(kHandler) ? runtime.lookupFunction(kHandler) : nullptr;
    if (!current || current == &handlerHook)
        return current != nullptr;
    g_handler = current;
    return runtime.replaceFunction(kHandler, &handlerHook);
}

void setEnabled(bool enabled) { g_enabled = enabled; }
void graphicsMemoryNeeded() { g_needed = 600u; }

void logCounters()
{
    std::fprintf(stderr, "[p3fes-native-packets] calls=%llu guest=%llu transfers left out=%llu flips=%llu counts=%llu callbacks=%llu\n",
                 g_calls, g_guestCalls, g_left, g_flips, g_counts, g_callbacks);
}
}
