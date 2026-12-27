#include "p3fes_call_trace.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <array>
#include <cstdio>
#include <utility>

namespace p3fes_call_trace
{
namespace
{
using GuestFunction = PS2Runtime::RecompiledFunction;
constexpr int kMax = 1700;
struct Entry { uint32_t address = 0u, calls = 0u, last = 0u, arg = 0u; GuestFunction original = nullptr; };
Entry g_entries[kMax];
int g_count = 0;

template <int I> void stub(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    Entry &e = g_entries[I];
    if (ctx->pc != e.address)
        return e.original(rdram, ctx, runtime);
    ++e.calls;
    e.arg = getRegU32(ctx, 4);
    e.original(rdram, ctx, runtime);
    e.last = getRegU32(ctx, 2);
}
template <size_t... Is> constexpr std::array<GuestFunction, sizeof...(Is)> makeStubs(std::index_sequence<Is...>)
{
    return {&stub<static_cast<int>(Is)>...};
}
}

int wrap(PS2Runtime &runtime, uint32_t from, uint32_t to)
{
    static const auto stubs = makeStubs(std::make_index_sequence<kMax>{});
    for (uint32_t address = from & ~7u; address < to && g_count < kMax; address += 8u)
    {
        if (!runtime.hasFunction(address))
            continue;
        const GuestFunction current = runtime.lookupFunction(address);
        if (!current)
            continue;
        g_entries[g_count] = {address, 0u, 0u, 0u, current};
        if (runtime.replaceFunction(address, stubs[static_cast<size_t>(g_count)]))
            ++g_count;
    }
    return g_count;
}

void report(uint32_t most)
{
    std::fprintf(stderr, "[calls] ---\n");
    for (int i = 0; i < g_count; ++i)
    {
        Entry &e = g_entries[i];
        if (e.calls != 0u && (most == 0u || e.calls <= most))
            std::fprintf(stderr, "[calls] %06X %u a0=%X v0=%X\n", e.address, e.calls, e.arg, e.last);
        e.calls = 0u;
    }
}
}
