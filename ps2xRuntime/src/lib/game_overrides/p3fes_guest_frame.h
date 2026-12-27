#pragma once

#include "p3fes_native_frame_cuts.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <cstdint>
#include <cstring>

// For native code that stands in for a guest function which calls others. A guest function that is called may have to wait.
// Then the generated function goes on from the return address, so its stack frame and saved registers must be as it keeps them.
namespace p3fes_guest
{
using U = uint32_t;
using Kind = PS2Runtime::GuestBranchKind;

inline U word(const uint8_t *ram, U a) { U v; std::memcpy(&v, ram + a, 4u); return v; }
inline U half(const uint8_t *ram, U a) { uint16_t v; std::memcpy(&v, ram + a, 2u); return v; }
inline float real(const uint8_t *ram, U a) { float v; std::memcpy(&v, ram + a, 4u); return v; }
inline void put(uint8_t *ram, U a, U v) { std::memcpy(ram + a, &v, 4u); }
inline void put(uint8_t *ram, U a, float v) { std::memcpy(ram + a, &v, 4u); }
inline void putHalf(uint8_t *ram, U a, U v) { const uint16_t h = static_cast<uint16_t>(v); std::memcpy(ram + a, &h, 2u); }
inline bool inRam(U a, U size) { return a >= 0x1000u && a % 4u == 0u && a <= PS2_RAM_SIZE - size; }

// Where a guest function keeps what it saves: $ra, `registers` from $s0 on (16 bytes each), `reals` from $f20 on (4 bytes each)
struct Layout { U size, back, registersAt, registers, realsAt, reals; };

struct Frame
{
    uint8_t *ram;
    R5900Context *ctx;
    const Layout &layout;
    U sp;
    Frame(uint8_t *r, R5900Context *c, const Layout &l) : ram(r), ctx(c), layout(l), sp(getRegU32(c, 29) - l.size)
    {
        std::memcpy(ram + sp + l.back, &ctx->r[31], 8u);
        for (U i = 0u; i < l.registers; ++i)
            std::memcpy(ram + sp + l.registersAt + 16u * i, &ctx->r[16u + i], 16u);
        for (U i = 0u; i < l.reals; ++i)
            std::memcpy(ram + sp + l.realsAt + 4u * i, &ctx->f[20u + i], 4u);
        SET_GPR_U32(ctx, 29, sp);
    }
    void leave()
    {
        for (U i = 0u; i < layout.registers; ++i)
            std::memcpy(&ctx->r[16u + i], ram + sp + layout.registersAt + 16u * i, 16u);
        for (U i = 0u; i < layout.reals; ++i)
            std::memcpy(&ctx->f[20u + i], ram + sp + layout.realsAt + 4u * i, 4u);
        uint64_t back;
        std::memcpy(&back, ram + sp + layout.back, 8u);
        SET_GPR_U64(ctx, 31, back);
        SET_GPR_U32(ctx, 29, sp + layout.size);
        ctx->pc = static_cast<U>(back);
    }
};

struct Guest
{
    uint8_t *ram;
    R5900Context *ctx;
    PS2Runtime *runtime;

    // Calls guest code as the instruction at `at` does. False: it has to wait, the guest goes on by itself at at + 8.
    bool call(U target, U at, U a0 = 0u, U a1 = 0u, U a2 = 0u, U a3 = 0u)
    {
        SET_GPR_U32(ctx, 4, a0);
        SET_GPR_U32(ctx, 5, a1);
        SET_GPR_U32(ctx, 6, a2);
        SET_GPR_U32(ctx, 7, a3);
        SET_GPR_U32(ctx, 31, at + 8u);
        return runtime->dispatchGuestBranch(ram, ctx, target, at, at + 8u, Kind::DirectCall, "JAL");
    }
    // A render state through RenderWare's function pointer
    bool state(U id, U value, U at)
    {
        if (p3fes_native_frame_cuts::setStateNow(ram, id, value))
            return true;
        SET_GPR_U32(ctx, 4, id);
        SET_GPR_U32(ctx, 5, value);
        SET_GPR_U32(ctx, 31, at + 8u);
        return runtime->dispatchGuestBranch(ram, ctx, word(ram, 0x960090u), at, at + 8u, Kind::IndirectCall, "JALR");
    }
    // 0x4D7F60 (2 blending, 3 test)
    bool sky(U id, U value, U at) { return p3fes_native_frame_cuts::setSkyStateNow(ram, id, value) || call(0x4D7F60u, at, id, value); }
    // The guest function does the rest from `at` on.
    void goOn(PS2Runtime::RecompiledFunction function, U at)
    {
        ctx->pc = at;
        function(ram, ctx, runtime);
    }

    // 0x4CB270: the frame has moved, RenderWare works out its place in the world later. Its pointers must be good.
    void moved(U frame)
    {
        constexpr U list = 0x96012Cu;
        const U root = word(ram, frame + 0xA0u);
        const uint8_t flags = ram[root + 3u];
        if ((flags & 3u) == 0u)
        {
            const U next = word(ram, list);
            put(ram, root + 8u, next);
            put(ram, root + 0xCu, list);
            put(ram, next + 4u, root + 8u);
            put(ram, list, root + 8u);
        }
        ram[root + 3u] = flags | 3u;
        ram[frame + 3u] |= 0xCu;
    }
    bool canMove(U frame) const { return inRam(frame, 0xA4u) && inRam(word(ram, frame + 0xA0u), 0x10u) && inRam(word(ram, 0x96012Cu), 8u); }
};
}
