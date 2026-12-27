#include "p3fes_native_floors.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// p3fes_native_floors_code.inc holds the six functions as plain C++, made by p3fes/scripts/floor_plan_code.py from the builder's own disc. It is not part of
// this repository, like everything that comes from the game. Without it the recompiled functions make the plan, a little slower.
#if __has_include("p3fes_native_floors_code.inc")

namespace p3fes_native_floors
{
namespace
{
constexpr uint32_t kMakeFloor = 0x1BD450u;
constexpr uint64_t kField = 0x869F60u; // what 0x1B9120 returns
PS2Runtime::RecompiledFunction g_original = nullptr;

struct Memory
{
    uint8_t *ram;
    template <class T>
    T get(uint32_t address) const
    {
        T value;
        std::memcpy(&value, ram + (address & PS2_RAM_MASK), sizeof value);
        return value;
    }
    template <class T>
    void put(uint32_t address, T value) const { std::memcpy(ram + (address & PS2_RAM_MASK), &value, sizeof value); }
    void fill(uint32_t address, uint8_t value, uint32_t size) const { std::memset(ram + (address & PS2_RAM_MASK), value, size); }
};

inline uint64_t sx(uint64_t value) { return static_cast<uint64_t>(int64_t{static_cast<int32_t>(static_cast<uint32_t>(value))}); }
inline uint64_t divide(uint64_t a, uint64_t b) // the rest; the divisors are the constants 11 and 12
{
    return sx(static_cast<uint32_t>(a) % static_cast<uint32_t>(b));
}

#include "p3fes_native_floors_code.inc"

// The whole plan in one go: nothing in it waits for anything, and nobody else reads the grid before the function returns.
void makeFloorHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    const uint32_t sp = getRegU32(ctx, 29), gp = getRegU32(ctx, 28);
    if (ctx->pc != kMakeFloor || (sp & 15u) != 0u || sp > PS2_RAM_SIZE || sp < 0x100000u || gp < 0x8000u || gp > PS2_RAM_SIZE - 0x8000u)
    {
        g_original(rdram, ctx, runtime);
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    const uint64_t result = makeFloor(Memory{rdram}, gp, sp, sx(getRegU32(ctx, 4)), sx(getRegU32(ctx, 5)), sx(getRegU32(ctx, 6)), sx(getRegU32(ctx, 7)), sx(getRegU32(ctx, 8)));
    SET_GPR_S32(ctx, 2, static_cast<int32_t>(result));
    ctx->pc = getRegU32(ctx, 31);
    std::fprintf(stderr, "[p3fes-floors] plan %d made in %.1f ms\n", static_cast<int>(getRegU32(ctx, 4)),
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
}
}

bool install(PS2Runtime &runtime)
{
    if (const char *option = std::getenv("P3FES_NATIVE_FLOORS"); option && *option == '0')
        return false;
    const PS2Runtime::RecompiledFunction current = runtime.hasFunction(kMakeFloor) ? runtime.lookupFunction(kMakeFloor) : nullptr;
    if (!current || current == &makeFloorHook)
        return current != nullptr;
    g_original = current;
    return runtime.replaceFunction(kMakeFloor, &makeFloorHook);
}
}

#else

namespace p3fes_native_floors
{
bool install(PS2Runtime &) { return false; }
}

#endif
