#include "p3fes_native_characters.h"
#include "p3fes_native_frame_cuts.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace p3fes_native_characters
{
namespace
{
using U = uint32_t;
using Fn = PS2Runtime::RecompiledFunction;
using Kind = PS2Runtime::GuestBranchKind;
constexpr U kGp = 0x7D2CF0u, kUpdate = 0x317730u, kDraw = 0x317A20u, kAnimate = 0x313490u, kAttach = 0x318D10u, kNoMovement = 0x9571D0u;
constexpr U kStep = kGp - 0x7F1Cu; // length of a frame
Fn g_update, g_drawing;
bool g_enabled = true;
unsigned long long g_updates, g_guestUpdates, g_draws, g_guestDraws, g_moves, g_guestMoves, g_parts, g_guestParts;

U word(const uint8_t *ram, U a) { U v; std::memcpy(&v, ram + a, 4u); return v; }
U half(const uint8_t *ram, U a) { uint16_t v; std::memcpy(&v, ram + a, 2u); return v; }
int32_t signedHalf(const uint8_t *ram, U a) { return static_cast<int16_t>(half(ram, a)); }
float real(const uint8_t *ram, U a) { float v; std::memcpy(&v, ram + a, 4u); return v; }
void put(uint8_t *ram, U a, U v) { std::memcpy(ram + a, &v, 4u); }
void put(uint8_t *ram, U a, float v) { std::memcpy(ram + a, &v, 4u); }
void putHalf(uint8_t *ram, U a, U v) { const uint16_t h = static_cast<uint16_t>(v); std::memcpy(ram + a, &h, 2u); }
bool inRam(U a, U size) { return a >= 0x1000u && a % 4u == 0u && a <= PS2_RAM_SIZE - size; }

// A guest function's stack frame: the return address at `returnAt`, the first `registers` saved registers from the bottom.
struct Frame
{
    uint8_t *ram;
    R5900Context *ctx;
    U sp, size, returnAt, registers;
    Frame(uint8_t *r, R5900Context *c, U frameSize, U at, U count) : ram(r), ctx(c), sp(getRegU32(c, 29) - frameSize), size(frameSize), returnAt(at), registers(count)
    {
        std::memcpy(ram + sp + returnAt, &ctx->r[31], 8u);
        for (U i = 0u; i < registers; ++i)
            std::memcpy(ram + sp + 16u * i, &ctx->r[16u + i], 16u);
        SET_GPR_U32(ctx, 29, sp);
    }
    void leave()
    {
        for (U i = 0u; i < registers; ++i)
            std::memcpy(&ctx->r[16u + i], ram + sp + 16u * i, 16u);
        uint64_t back;
        std::memcpy(&back, ram + sp + returnAt, 8u);
        SET_GPR_U64(ctx, 31, back);
        SET_GPR_U32(ctx, 29, sp + size);
        ctx->pc = static_cast<U>(back);
    }
};

struct Guest
{
    uint8_t *ram;
    R5900Context *ctx;
    PS2Runtime *runtime;

    // Calls guest code as the instruction at `at` does. False: it has to wait, the guest goes on by itself at at + 8.
    bool call(U target, U at, U a0, U a1 = 0u, U a2 = 0u, U a3 = 0u)
    {
        SET_GPR_U32(ctx, 4, a0);
        SET_GPR_U32(ctx, 5, a1);
        SET_GPR_U32(ctx, 6, a2);
        SET_GPR_U32(ctx, 7, a3);
        SET_GPR_U32(ctx, 31, at + 8u);
        return runtime->dispatchGuestBranch(ram, ctx, target, at, at + 8u, Kind::DirectCall, "JAL");
    }
    // Goes on in the middle of a guest function, for which registers and stack are ready. True: it came back to `back`.
    bool goOn(U function, U at, U back)
    {
        ctx->pc = at;
        runtime->lookupFunction(function)(ram, ctx, runtime);
        return ctx->pc == back;
    }

    // The movement a slot plays: 0 none or an empty place, 1 the one that stands still, else its data.
    U movement(U slot, int32_t index) const
    {
        const U set = word(ram, slot + 0x2Cu);
        if (set == 0u || index >= static_cast<int32_t>(half(ram, set + 4u)))
            return 0u;
        const U data = word(ram, word(ram, set) + 0x40u + 0x50u * static_cast<U>(index));
        return data == kNoMovement ? 1u : data;
    }
    bool sane(U slot, int32_t index) const
    {
        const U set = word(ram, slot + 0x2Cu);
        if (set == 0u)
            return true;
        if (!inRam(set, 8u))
            return false;
        return index >= static_cast<int32_t>(half(ram, set + 4u)) || inRam(word(ram, set), 0x44u + 0x50u * static_cast<U>(index));
    }

    // 0x313490 (slot, slot before): moves a slot on by a frame and works out its bones. Called from 0x317808. `last` becomes
    // the slot that was worked out last.
    bool animate(U slot, U &last)
    {
        constexpr U at = 0x317808u;
        const int32_t index = signedHalf(ram, slot + 4u);
        if (index < 0)
            return true;
        const U flags = half(ram, slot), bones = word(ram, slot + 0x20u);
        const float step = FPU_MUL_S(real(ram, kStep), real(ram, slot + 8u));
        const bool moves = !FPU_C_OLE_S(step, 0.0f) || (flags & 6u) != 0u;
        if (ram[slot + 2u] == 1u || !inRam(bones, 0x24u) || !inRam(word(ram, bones + 0x20u), 8u) || !sane(slot, index) ||
            (moves && FPU_C_OLT_S(real(ram, slot + 0x1Cu), 1.0f)) || (flags & 0x10u) != 0u || ((flags & 2u) != 0u && last != 0u))
        {
            ++g_guestMoves;
            if (!call(kAnimate, at, slot, last))
                return false;
            last = getRegU32(ctx, 2);
            return true;
        }
        ++g_moves;
        U data = movement(slot, index);
        if (!moves && data <= 1u)
        {
            last = slot;
            return true;
        }
        SET_GPR_U32(ctx, 31, at + 8u);
        Frame frame(ram, ctx, 0x40u, 0x30u, 3u);
        SET_GPR_S32(ctx, 16, index);
        SET_GPR_U32(ctx, 17, last);
        SET_GPR_U32(ctx, 18, slot);
        if (moves)
        {
            if (data > 1u)
            {
                ctx->f[12] = step;
                if (!call(0x4B7240u, 0x31372Cu, word(ram, bones + 0x20u)))
                    return false;
                // The game's own code can run in there
                if ((half(ram, slot) & 0x12u) != (flags & 0x12u) || word(ram, slot + 0x20u) != bones || !sane(slot, index))
                {
                    if (!goOn(kAnimate, 0x313734u, at + 8u))
                        return false;
                    last = getRegU32(ctx, 2);
                    return true;
                }
                data = movement(slot, index);
            }
            else if (data == 0u)
                put(ram, slot + 0xCu, FPU_ADD_S(real(ram, slot + 0xCu), step));
            putHalf(ram, slot, half(ram, slot) & 0xFFFBu);
        }
        if (data > 1u)
        {
            if (half(ram, slot + 0x4Cu) & 0x1E0u) // it looks at something
            {
                if (!call(0x311730u, 0x313878u, bones, slot, slot + 0x4Cu, 0u))
                    return false;
                putHalf(ram, slot + 0x4Cu, half(ram, slot + 0x4Cu) | 0x4000u);
            }
            else
            {
                if (!call(0x466EF0u, 0x313898u, bones))
                    return false;
                putHalf(ram, slot + 0x4Cu, half(ram, slot + 0x4Cu) & 0xBFFFu);
            }
            put(ram, slot + 0xCu, word(ram, word(ram, word(ram, slot + 0x20u) + 0x20u) + 4u));
        }
        frame.leave();
        last = slot;
        return true;
    }

    // 0x315010: the frame below `parent` whose id is `id`. A match ends the row it is in, not the walk.
    bool find(U parent, U offset, U id, U &found, U depth) const
    {
        U count = 0u;
        for (U child = word(ram, parent + 0x98u); child != 0u; child = word(ram, child + 0x9Cu))
        {
            if (depth > 128u || ++count > 4096u || !inRam(child, 0xA4u) || !inRam(child + offset, 4u))
                return false;
            if (word(ram, child + offset) == id)
            {
                found = child;
                return true;
            }
            if (!find(child, offset, id, found, depth + 1u))
                return false;
        }
        return true;
    }

    // 0x318D10 (model, place, matrix of the part): hangs a part on a bone. Called from 0x317974.
    bool attach(U model, U place, U part)
    {
        constexpr U at = 0x317974u;
        const U list = word(ram, model + 0x3F0u), clump = word(ram, model + 0xDCu);
        const auto guest = [&] {
            ++g_guestParts;
            return call(kAttach, at, model, place, part);
        };
        if (!inRam(list, 8u) || !inRam(clump, 8u))
            return guest();
        const U count = half(ram, list), places = word(ram, list + 4u), offset = word(ram, kGp - 0x45C0u);
        if (count != 0u && !inRam(places, 0x50u * count))
            return guest();
        U spot = places;
        const U end = places + 0x50u * count;
        while (spot != end && word(ram, spot + 0x40u) != (place & 0xFFFFu))
            spot += 0x50u;
        if (spot == end)
            return true;
        const U id = word(ram, spot + 0x44u), root = word(ram, clump + 4u);
        if (!inRam(root, 0xA4u) || !inRam(root + offset, 4u))
            return guest();
        U bone = root;
        if (word(ram, root + offset) != id)
        {
            bone = 0u;
            if (!find(root, offset, id, bone, 0u))
                return guest();
            if (bone == 0u)
                return true;
        }
        if (!inRam(word(ram, bone + 0xA0u), 4u))
            return guest();
        ++g_parts;
        SET_GPR_U32(ctx, 31, at + 8u);
        Frame frame(ram, ctx, 0x60u, 0x40u, 4u);
        SET_GPR_U32(ctx, 16, part);
        SET_GPR_U32(ctx, 17, id);
        SET_GPR_U32(ctx, 18, bone);
        SET_GPR_U32(ctx, 19, spot);
        // A place in the world that is old is worked out first
        if ((ram[word(ram, bone + 0xA0u) + 3u] & 1u) != 0u && !call(0x4CB2F0u, 0x318E1Cu, bone))
            return false;
        if (!call(0x4C2F30u, 0x318E30u, part, spot, bone + 0x50u))
            return false;
        frame.leave();
        return true;
    }

    void update(U model)
    {
        if ((half(ram, model + 0xD8u) & 0x1000u) == 0u) // not there yet
        {
            ctx->pc = getRegU32(ctx, 31);
            return;
        }
        Frame frame(ram, ctx, 0x90u, 0x40u, 4u);
        const U clump = word(ram, model + 0xDCu), matrix = frame.sp + 0x50u, top = word(ram, clump + 4u);
        SET_GPR_U32(ctx, 16, top);
        SET_GPR_U32(ctx, 18, model);
        if (!call(0x4C2F30u, 0x317770u, matrix, model + 0x40u, model) || !call(0x4CB7F0u, 0x317784u, top, matrix, 0u))
            return;
        for (U i = 0u; i < 5u; ++i)
            if (const U part = word(ram, model + 0x3B8u + 12u * i); part != 0u && !inRam(part, 0x428u))
            {
                goOn(kUpdate, 0x31778Cu, 0u);
                return;
            }
        for (U i = 0u; i < 5u; ++i)
            if (const U part = word(ram, model + 0x3B8u + 12u * i); part != 0u)
                std::memcpy(ram + part + 0x90u, ram + matrix, 64u);
        if (half(ram, model + 0x138u) & 0x1E0u)
            std::memcpy(ram + model + 0x168u, ram + model + 0x80u, 12u);
        U last = 0u;
        SET_GPR_U64(ctx, 17, 0u);
        for (U i = 0u; i < 4u; ++i)
        {
            if (word(ram, model + 0x118u + 0x9Cu * i) == 0u && (i != 0u || word(ram, model + 0x35Cu) == 0u))
                continue;
            SET_GPR_U64(ctx, 16, i);
            if (!animate(model + 0xECu + 0x9Cu * i, last))
                return;
            SET_GPR_U32(ctx, 17, last);
        }
        SET_GPR_U64(ctx, 16, 4u);
        const U extra = word(ram, model + 0x37Cu);
        if (extra != 0u && (!inRam(extra, 12u) || word(ram, extra + 8u) != 0u) && !call(0x314D30u, 0x317828u, model + 0x364u))
            return;
        if (const U shadow = word(ram, model + 0x3F4u); shadow != 0u)
        {
            if (!call(0x31DDA0u, 0x317840u, shadow, model + 0x80u) || !call(0x31D9C0u, 0x317850u, word(ram, model + 0x3F4u), model))
                return;
        }
        for (U i = 0u; i < 4u; ++i)
            if (const U effect = word(ram, model + 0x11Cu + 0x9Cu * i); effect != 0u)
            {
                SET_GPR_U64(ctx, 16, i);
                if (!call(0x311480u, 0x31788Cu, effect, model))
                    return;
            }
        if (sounds(model + 0x3F8u) && !call(0x31F5C0u, 0x3178A8u, model + 0x3F8u))
            return;
        for (U i = 0u; i < 5u; ++i)
        {
            const U entry = model + 12u * i;
            if ((ram[entry + 0x3B4u] & 1u) == 0u || word(ram, entry + 0x3B8u) == 0u)
                continue;
            SET_GPR_U64(ctx, 17, i);
            SET_GPR_U32(ctx, 16, entry + 0x3B8u);
            const int state = ready(model, i, 0x3178F4u);
            if (state < 0)
                return;
            if (state == 0)
                continue;
            U part = word(ram, entry + 0x3B8u);
            if (!inRam(part, 0x428u))
            {
                goOn(kUpdate, 0x3178FCu, 0u);
                return;
            }
            std::memmove(ram + part + 0x40u, ram + model + 0x40u, 64u);
            if (const U place = word(ram, entry + 0x3BCu); place != 0xFFFFFFFFu)
            {
                SET_GPR_U32(ctx, 19, entry + 0x3BCu);
                if (!attach(model, place, part))
                    return;
                part = word(ram, entry + 0x3B8u);
            }
            else
                std::memmove(ram + part, ram + model, 64u);
            const U speed = word(ram, model + 0xF4u);
            put(ram, part + 0xF4u, speed);
            put(ram, part + 0x36Cu, speed);
            if (!call(kUpdate, 0x3179E0u, part))
                return;
        }
        frame.leave();
    }

    // 0x319770 (model, i): 1 part i is there, 0 it is still being read, -1 the guest goes on by itself. $v0 is the answer.
    int ready(U model, U i, U at)
    {
        const U part = word(ram, model + 0x3B8u + 12u * i);
        if (inRam(part, 0x428u) && (half(ram, part + 0xD8u) & 0x1000u) != 0u)
        {
            SET_GPR_U32(ctx, 2, 1u);
            return 1;
        }
        if (!call(0x319770u, at, model, i))
            return -1;
        return GPR_U64(ctx, 2) != 0u;
    }

    bool state(U id, U value, U at)
    {
        if (p3fes_native_frame_cuts::setStateNow(ram, id, value))
            return true;
        SET_GPR_U32(ctx, 4, id);
        SET_GPR_U32(ctx, 5, value);
        SET_GPR_U32(ctx, 31, at + 8u);
        return runtime->dispatchGuestBranch(ram, ctx, word(ram, 0x960090u), at, at + 8u, Kind::IndirectCall, "JALR");
    }

    // The model itself: states, colour, parts. False: the guest goes on by itself.
    bool parts(U model, U sp)
    {
        const auto flags = [&] { return half(ram, model + 0xD8u); };
        SET_GPR_U32(ctx, 18, 0x960090u);
        if (!state(6u, (flags() & 8u) != 0u, 0x317A98u) || !state(8u, (flags() & 0x10u) != 0u, 0x317AB4u) || !state(14u, (flags() & 0x100u) != 0u, 0x317AD0u) ||
            !state(20u, (flags() & 0x40u) != 0u ? 3u : 2u, 0x317B00u))
            return false;
        if (word(ram, model + 0x35Cu) != 0u && signedHalf(ram, model + 0xF0u) >= 0 && !call(0x313CA0u, 0x317B10u, model + 0x35Cu, model + 0xECu))
            return false;
        put(ram, sp + 0x58u, model + 0xD0u);
        putHalf(ram, sp + 0x5Cu, 0u);
        if (!call(0x4916D0u, 0x317B34u, word(ram, model + 0xDCu), 0x315F50u, sp + 0x58u))
            return false;
        const U now = flags();
        if ((now & 0x20u) != 0u && ram[model + 0xD3u] != 0xFFu)
            return call(0x315C20u, 0x317C20u, model);
        const U list = word(ram, model + 0xE0u);
        SET_GPR_U32(ctx, 18, list);
        if (list == 0u)
            return call(0x4D7F60u, 0x317B70u, 2u, word(ram, model + 0xE4u)) && call(0x4D7F60u, 0x317B80u, 3u, word(ram, model + 0xE8u)) &&
                   call(0x1A88E0u, 0x317B8Cu, word(ram, model + 0xDCu));
        const U depth = (now & 0x18u) == 0x18u, at = depth ? 0x317BB4u : 0x317BECu;
        return call(0x1A7B50u, at, list, depth) && call(0x1A7FC0u, at + 0x10u, list, depth) && call(0x1A8140u, at + 0x20u, list, depth);
    }

    void draw(U model)
    {
        if ((half(ram, model + 0xD8u) & 0x1000u) == 0u)
        {
            ctx->pc = getRegU32(ctx, 31);
            return;
        }
        Frame frame(ram, ctx, 0x70u, 0x40u, 4u);
        SET_GPR_U64(ctx, 16, 0u);
        SET_GPR_U32(ctx, 17, model);
        if ((half(ram, model + 0xD8u) & 4u) == 0u && !call(kUpdate, 0x317A5Cu, model))
            return;
        if ((half(ram, model + 0xD8u) & 2u) == 0u && ram[model + 0xD3u] != 0u)
        {
            if (!parts(model, frame.sp))
                return;
            if (word(ram, model + 0x3F4u) != 0u) // a shadow or a glow with it
            {
                ++g_guestDraws;
                goOn(kDraw, 0x317C28u, 0u);
                return;
            }
            for (U i = 0u; i < 4u; ++i)
                if (word(ram, model + 0x11Cu + 0x9Cu * i) != 0u) // effects of its movements
                {
                    ++g_guestDraws;
                    SET_GPR_U64(ctx, 18, i);
                    goOn(kDraw, 0x317F88u, 0u);
                    return;
                }
            for (U i = 0u; i < 5u; ++i)
            {
                const U entry = model + 12u * i;
                if ((ram[entry + 0x3B4u] & 1u) == 0u || word(ram, entry + 0x3B8u) == 0u)
                    continue;
                SET_GPR_U32(ctx, 18, entry + 0x3B8u);
                SET_GPR_U64(ctx, 19, i);
                const int state = ready(model, i, 0x3180B8u);
                if (state < 0)
                    return;
                if (state == 0)
                    continue;
                U part = word(ram, entry + 0x3B8u);
                if (!inRam(part, 0x428u))
                {
                    goOn(kDraw, 0x3180C0u, 0u);
                    return;
                }
                put(ram, frame.sp + 0x64u, 1u);
                if (!call(0x4916D0u, 0x3180E4u, word(ram, part + 0xDCu), 0x316360u, frame.sp + 0x64u))
                    return;
                if (word(ram, frame.sp + 0x64u) != 0u)
                    continue;
                part = word(ram, entry + 0x3B8u);
                put(ram, part + 0xD0u, word(ram, model + 0xD0u));
                putHalf(ram, part + 0xD8u, (half(ram, part + 0xD8u) & 0xFFDFu) | (half(ram, model + 0xD8u) & 0x20u));
                if (!call(kDraw, 0x318144u, part))
                    return;
            }
        }
        const U flags = half(ram, model + 0xD8u);
        if ((flags & 2u) == 0u)
        {
            if ((flags & 1u) != 0u && !call(0x3151D0u, 0x318184u, model))
                return;
            if (half(ram, model + 0xD4u) != 5u && (half(ram, model + 0xD8u) & 0x8000u) == 0u && ram[model + 0xD3u] != 0u && !materials(model))
                return;
        }
        frame.leave();
    }

    // Movements of the materials, of the model and of what hangs on it
    bool materials(U model)
    {
        const auto one = [&](U of, U at) {
            const U moving = word(ram, of + 0x360u);
            if (word(ram, of + 0x35Cu) == 0u || moving == 0u)
                return true;
            ctx->f[12] = 0.0f;
            ctx->f[13] = 1.0f;
            return call(0x320640u, at, moving);
        };
        if (!one(model, 0x3181DCu))
            return false;
        for (U i = 0u; i < 5u; ++i)
        {
            const U entry = model + 12u * i;
            if ((ram[entry + 0x3B4u] & 1u) == 0u || word(ram, entry + 0x3B8u) == 0u)
                continue;
            SET_GPR_U64(ctx, 18, i);
            SET_GPR_U32(ctx, 19, entry + 0x3B8u);
            const int state = ready(model, i, 0x31822Cu);
            if (state < 0)
                return false;
            if (state == 0)
                continue;
            const U part = word(ram, entry + 0x3B8u);
            if (!inRam(part, 0x428u))
                return goOn(kDraw, 0x318234u, 0u);
            if (!one(part, 0x318268u))
                return false;
        }
        return true;
    }

    // Whether 0x31F5C0 has anything to do: sounds and rumble that wait for their time, or a file still being read
    bool sounds(U at) const
    {
        const U file = word(ram, at);
        return file != 0u && (!inRam(file, 0x10u) || (half(ram, file + 0xEu) & 1u) == 0u || signedHalf(ram, at + 0xCu) >= 0 ||
                              signedHalf(ram, at + 0x1Cu) >= 0 || signedHalf(ram, at + 0x1Cu) == -2);
    }
};

bool usable(const uint8_t *ram, const R5900Context *ctx, U entry)
{
    const U model = getRegU32(ctx, 4), sp = getRegU32(ctx, 29);
    if (!g_enabled || ctx->pc != entry || getRegU32(ctx, 28) != kGp || !inRam(model, 0x428u) || sp % 16u != 0u || sp < 0x3000u || sp > PS2_RAM_SIZE)
        return false;
    const U clump = word(ram, model + 0xDCu);
    return (half(ram, model + 0xD8u) & 0x1000u) == 0u || (inRam(clump, 0x10u) && inRam(word(ram, clump + 4u), 0xA4u));
}

void updateHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (!usable(ram, ctx, kUpdate))
    {
        g_guestUpdates += ctx->pc == kUpdate;
        return g_update(ram, ctx, runtime);
    }
    ++g_updates;
    Guest{ram, ctx, runtime}.update(getRegU32(ctx, 4));
}

void drawHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (!usable(ram, ctx, kDraw))
    {
        g_guestDraws += ctx->pc == kDraw;
        return g_drawing(ram, ctx, runtime);
    }
    ++g_draws;
    Guest{ram, ctx, runtime}.draw(getRegU32(ctx, 4));
}
}

bool install(PS2Runtime &runtime)
{
    if (const char *option = std::getenv("P3FES_NATIVE_CHARACTERS"); option && *option == '0')
        return false;
    const auto bind = [&](U address, Fn hook, Fn &original) {
        const Fn current = runtime.hasFunction(address) ? runtime.lookupFunction(address) : nullptr;
        if (!current || current == hook)
            return current != nullptr;
        original = current;
        return runtime.replaceFunction(address, hook);
    };
    const bool update = bind(kUpdate, &updateHook, g_update);
    return bind(kDraw, &drawHook, g_drawing) && update;
}

void setEnabled(bool enabled) { g_enabled = enabled; }

void logCounters()
{
    std::fprintf(stderr, "[p3fes-native-characters] updates=%llu guest=%llu draws=%llu guest=%llu movements=%llu guest=%llu parts on a bone=%llu guest=%llu\n", g_updates, g_guestUpdates,
                 g_draws, g_guestDraws, g_moves, g_guestMoves, g_parts, g_guestParts);
}
}
