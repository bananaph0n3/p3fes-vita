#include "p3fes_native_glyphs.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <cstdlib>
#include <cstring>

namespace p3fes_native_glyphs
{
namespace
{
using U = uint32_t;
using Fn = PS2Runtime::RecompiledFunction;
constexpr U kUnpack = 0x3B47B0u, kPlace = 0x3B3F90u, kLock = 0x4CE200u, kUnlock = 0x4CDE00u, kOrder = 0x6A28F0u, kMost = 0x1000u;
constexpr int kLengthAt = -0x46A0; // from gp
Fn g_unpack, g_place;
bool g_enabled = true;

U word(const uint8_t *ram, U a) { U v; std::memcpy(&v, ram + a, 4u); return v; }
U half(const uint8_t *ram, U a) { uint16_t v; std::memcpy(&v, ram + a, 2u); return v; }
bool inRam(U a, U size) { return a >= 0x1000u && size <= PS2_RAM_SIZE && a <= PS2_RAM_SIZE - size; }
bool apart(U a, U n, U b, U m) { return a + n <= b || b + m <= a; }

// The font holds a tree of 6-byte nodes, {?, child for 0, child for 1}, where a leaf has no first child and its byte instead of
// the second, the bit at which every letter starts, and the bits in 16-bit words, lowest first.
bool unpack(uint8_t *ram, R5900Context *ctx)
{
    const U to = getRegU32(ctx, 4), letter = getRegU32(ctx, 5), font = getRegU32(ctx, 7);
    const U length = getRegU32(ctx, 28) + static_cast<U>(kLengthAt);
    if (!inRam(font, 12u) || !inRam(length, 4u) || (font | length) % 4u != 0u || letter >= 0x10000u)
        return false;
    const U tree = word(ram, font), starts = word(ram, font + 4u) + letter * 4u, bits = word(ram, font + 8u);
    if (!inRam(starts, 8u) || !inRam(tree, 0x60002u) || tree % 2u != 0u || bits % 2u != 0u)
        return false;
    const U from = word(ram, starts), end = word(ram, starts + 4u);
    if (end <= from || end - from > kMost * 16u || !inRam(bits, 2u) || !inRam(bits + (from >> 4u) * 2u, (end - from) / 8u + 4u) ||
        !inRam(to, kMost))
        return false;
    uint8_t out[kMost];
    U size = 0u, node = 0u;
    for (U at = from; at != end; ++at)
    {
        const U bit = half(ram, bits + (at >> 4u) * 2u) >> (at & 15u) & 1u;
        node = half(ram, tree + node * 6u + 2u + bit * 2u);
        if (half(ram, tree + node * 6u + 2u) != 0u)
            continue;
        if (size == kMost)
            return false;
        out[size++] = ram[tree + node * 6u + 4u];
        node = 0u;
    }
    std::memcpy(ram + to, out, size);
    std::memcpy(ram + length, &size, 4u);
    SET_GPR_U32(ctx, 2, size);
    return true;
}

void unpackHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (ctx->pc != kUnpack || !g_enabled || !unpack(ram, ctx))
        return g_unpack(ram, ctx, runtime);
    ctx->pc = getRegU32(ctx, 31);
}

void placeHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U glyph = getRegU32(ctx, 4), points = getRegU32(ctx, 5), frame = getRegU32(ctx, 29) - 0x140u;
    if (ctx->pc != kPlace || !g_enabled || !inRam(glyph, 0x1Cu) || glyph % 4u != 0u || !inRam(points, 0x200u) || !inRam(frame, 0x140u) ||
        frame % 16u != 0u)
        return g_place(ram, ctx, runtime);
    // The guest's frame and registers, so that it can take over behind each of the calls.
    for (U i = 0u; i < 3u; ++i)
        std::memcpy(ram + frame + 16u * i, ctx->r + 16u + i, 16u);
    std::memcpy(ram + frame + 0x30u, ctx->r + 31, 8u);
    std::memcpy(ram + frame + 0x40u, ram + kOrder, 0x100u);
    SET_GPR_VEC(ctx, 16, GPR_VEC(ctx, 6));
    SET_GPR_VEC(ctx, 17, GPR_VEC(ctx, 4));
    SET_GPR_VEC(ctx, 18, GPR_VEC(ctx, 5));
    SET_GPR_U32(ctx, 29, frame);
    const auto call = [&](U target, U back) {
        SET_GPR_U32(ctx, 4, word(ram, glyph + 0x14u));
        SET_GPR_U32(ctx, 31, back);
        return runtime->dispatchGuestBranch(ram, ctx, target, back - 8u, back, PS2Runtime::GuestBranchKind::DirectCall, "JAL");
    };
    SET_GPR_U32(ctx, 5, 0u);
    SET_GPR_U32(ctx, 6, 9u);
    if (!call(kLock, 0x3B402Cu))
        return;
    const U to = getRegU32(ctx, 2);
    if (!inRam(to, 0x8000u) || !apart(to, 0x8000u, points, 0x200u) || !apart(to, 0x8000u, frame, 0x140u))
        return g_place(ram, ctx, runtime);
    uint16_t order[128];
    std::memcpy(order, ram + kOrder, sizeof(order));
    const uint8_t *from = ram + points;
    for (U y = 0u; y < 32u; ++y)
    {
        const uint16_t *line = order + (y & 7u) * 16u; // 0 to 3 and 4 to 7
        for (U x = 0u; x < 32u; ++x)
        {
            const U point = (line[x & 15u] + (x >> 4u << 5u) + (y >> 2u << 7u)) & 0xFFFFu;
            const uint8_t value = x & 1u ? *from++ >> 4u : *from & 15u;
            uint8_t &pair = ram[to + point / 2u];
            pair = point & 1u ? pair | value << 4u : value;
        }
    }
    if (call(kUnlock, 0x3B4124u))
        g_place(ram, ctx, runtime); // the palette
}
}

bool install(PS2Runtime &runtime)
{
    if (const char *option = std::getenv("P3FES_NATIVE_GLYPHS"); option && *option == '0')
        return false;
    const auto bind = [&](U address, Fn hook, Fn &original) {
        const Fn current = runtime.hasFunction(address) ? runtime.lookupFunction(address) : nullptr;
        if (!current || current == hook)
            return current != nullptr;
        original = current;
        return runtime.replaceFunction(address, hook);
    };
    const bool unpacks = bind(kUnpack, &unpackHook, g_unpack);
    return bind(kPlace, &placeHook, g_place) && unpacks;
}

void setEnabled(bool enabled) { g_enabled = enabled; }
}
