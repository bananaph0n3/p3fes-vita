#include "p3fes_native_streams.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace p3fes_native_streams
{
namespace
{
using U = uint32_t;
using Fn = PS2Runtime::RecompiledFunction;
constexpr U kRead = 0x4C5250u, kReadInts = 0x4C1910u, kReadReals = 0x4C18B0u, kHead = 0x4C1450u, kFind = 0x4C1600u, kCacheRead = 0x101810u;
Fn g_read, g_readInts, g_readReals, g_head, g_find;
unsigned long long g_native = 0u, g_guest = 0u, g_bytes = 0u, g_kinds[8] = {};

U word(const uint8_t *ram, U a) { U v; std::memcpy(&v, ram + a, 4u); return v; }
void put(uint8_t *ram, U a, U v) { std::memcpy(ram + a, &v, 4u); }
bool inRam(U a, U size) { return a >= 0x1000u && size <= PS2_RAM_SIZE && a <= PS2_RAM_SIZE - size; }
bool aligned(U a, U size) { return (a & 3u) == 0u && inRam(a, size); }

// What is left in the stream: where it lies, how much, and the word that counts what has been read.
struct Rest { U data = 0u, left = 0u, position = 0u; };
bool rest(const uint8_t *ram, U stream, Rest &out)
{
    if (!aligned(stream, 0x20u))
        return false;
    const U kind = word(ram, stream);
    U base, size;
    if (kind == 3u) // memory: position, size, where it lies
    {
        out.position = stream + 0xCu;
        size = word(ram, stream + 0x10u);
        base = word(ram, stream + 0x14u);
    }
    else if (kind == 2u || (kind == 4u && word(ram, stream + 0x10u) == kCacheRead)) // a file of the cache, through RwFread or directly
    {
        const U file = word(ram, stream + (kind == 2u ? 0xCu : 0x1Cu));
        const U system = kind == 2u && aligned(file, 0x104u) ? word(ram, file + 0x50u) : 0u;
        if (kind == 2u && (!aligned(system, 0x34u) || word(ram, system + 0x30u) != kCacheRead))
            return false;
        if (!aligned(file, 0x104u))
            return false;
        base = word(ram, file + 0xF8u);
        size = word(ram, file + 0xFCu);
        out.position = file + 0x100u;
    }
    else
        return false;
    const U at = word(ram, out.position);
    // Some streams are opened with a size of "as long as you like": what lies in the memory of the game counts then.
    if (at >= size || base > PS2_RAM_SIZE || at >= PS2_RAM_SIZE - base || !inRam(base + at, 1u) || size > 0x7FFFFFFFu)
        return false;
    out.data = base + at;
    out.left = std::min(size - at, PS2_RAM_SIZE - out.data);
    return true;
}

bool take(uint8_t *ram, U stream, U to, U size)
{
    Rest r;
    if (size == 0u || !rest(ram, stream, r) || r.left < size || !inRam(to, size) || (to < r.data + size && r.data < to + size))
        return false;
    std::memcpy(ram + to, ram + r.data, size);
    put(ram, r.position, word(ram, r.position) + size);
    ++g_native;
    g_bytes += size;
    return true;
}

struct Head { U kind, size, version, build; };
bool head(const uint8_t *ram, U stream, Rest &r, Head &h)
{
    if (!rest(ram, stream, r) || r.left < 12u)
        return false;
    U id;
    std::memcpy(&h, ram + r.data, 8u);
    std::memcpy(&id, ram + r.data + 8u, 4u);
    if ((id & 0xFFFF0000u) == 0u)
    {
        h.version = id << 8u;
        h.build = 0u;
    }
    else
    {
        h.version = (((id >> 14u) & 0x3FF00u) + 0x30000u) | ((id >> 16u) & 0x3Fu);
        h.build = id & 0xFFFFu;
    }
    return true;
}

void done(R5900Context *ctx, U value)
{
    SET_GPR_S32(ctx, 2, static_cast<int32_t>(value));
    ctx->pc = getRegU32(ctx, 31);
}

void readHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U size = getRegU32(ctx, 6);
    if (ctx->pc == kRead && take(ram, getRegU32(ctx, 4), getRegU32(ctx, 5), size))
        return done(ctx, size);
    if (ctx->pc == kRead)
    {
        ++g_guest;
        const U stream = getRegU32(ctx, 4), kind = aligned(stream, 0x20u) ? word(ram, stream) : 0u;
        ++g_kinds[std::min(kind, 7u)];
        static unsigned lines = 0u;
        if (kind == 4u && word(ram, stream + 0x10u) != kCacheRead && lines < 6u && ++lines)
            std::fprintf(stderr, "[p3fes-streams] read by %08X, caller %08X\n", word(ram, stream + 0x10u), getRegU32(ctx, 31));
    }
    g_read(ram, ctx, runtime);
}

template <U kAddress, Fn *kOriginal>
void numbersHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U stream = getRegU32(ctx, 4);
    if (ctx->pc == kAddress && take(ram, stream, getRegU32(ctx, 5), getRegU32(ctx, 6)))
        return done(ctx, stream);
    (*kOriginal)(ram, ctx, runtime);
}

// (stream, kind, size, version, build): the last four are places for the answers, or 0
void headHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    Rest r;
    Head h;
    const U to[4] = {getRegU32(ctx, 5), getRegU32(ctx, 6), getRegU32(ctx, 7), getRegU32(ctx, 8)};
    if (ctx->pc != kHead || !std::all_of(to, to + 4, [](U a) { return a == 0u || aligned(a, 4u); }) || !head(ram, getRegU32(ctx, 4), r, h))
        return g_head(ram, ctx, runtime);
    put(ram, r.position, word(ram, r.position) + 12u);
    ++g_native;
    // in the order of the game: kind, size, build, version
    if (to[0]) put(ram, to[0], h.kind);
    if (to[1]) put(ram, to[1], h.size);
    if (to[3]) put(ram, to[3], h.build);
    if (to[2]) put(ram, to[2], h.version);
    done(ctx, 1u);
}

// (stream, kind, place for the size or 0, place for the version or 0)
void findHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    Rest r;
    Head h;
    const U size = getRegU32(ctx, 6), version = getRegU32(ctx, 7);
    if (ctx->pc != kFind || (size != 0u && !aligned(size, 4u)) || (version != 0u && !aligned(version, 4u)) || !head(ram, getRegU32(ctx, 4), r, h) ||
        h.kind != getRegU32(ctx, 5) || h.version < 0x35000u || h.version >= 0x37003u)
        return g_find(ram, ctx, runtime);
    put(ram, r.position, word(ram, r.position) + 12u);
    ++g_native;
    if (size) put(ram, size, h.size);
    if (version) put(ram, version, h.version);
    done(ctx, 1u);
}
}

bool install(PS2Runtime &runtime)
{
    if (const char *option = std::getenv("P3FES_NATIVE_STREAMS"); option && *option == '0')
        return false;
    const auto bind = [&](U address, Fn hook, Fn &original) {
        const Fn current = runtime.hasFunction(address) ? runtime.lookupFunction(address) : nullptr;
        if (!current || current == hook)
            return current != nullptr;
        original = current;
        return runtime.replaceFunction(address, hook);
    };
    const bool read = bind(kRead, &readHook, g_read), ints = bind(kReadInts, &numbersHook<kReadInts, &g_readInts>, g_readInts);
    const bool reals = bind(kReadReals, &numbersHook<kReadReals, &g_readReals>, g_readReals), heads = bind(kHead, &headHook, g_head);
    return bind(kFind, &findHook, g_find) && read && ints && reals && heads;
}

void logCounters()
{
    std::fprintf(stderr, "[p3fes-streams] pieces read native=%llu (%llu KB), left to the guest=%llu (file %llu, at the end %llu, others %llu)\n", g_native, g_bytes >> 10u, g_guest,
                 g_kinds[1] + g_kinds[2], g_kinds[3], g_guest - g_kinds[1] - g_kinds[2] - g_kinds[3]);
}
}
