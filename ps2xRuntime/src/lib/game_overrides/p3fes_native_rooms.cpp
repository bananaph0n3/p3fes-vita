#include "p3fes_native_rooms.h"
#include "p3fes_guest_frame.h"

#include <cstdio>
#include <cstdlib>

namespace p3fes_native_rooms
{
namespace
{
using namespace p3fes_guest;
using Fn = PS2Runtime::RecompiledFunction;
constexpr U kSolid = 0x1B3E50u, kClear = 0x1B4720u, kGp = 0x7D2CF0u;
constexpr Layout kLayout{0xA0u, 0x30u, 0u, 3u, 0u, 0u};
constexpr U kDirectionalSaved = 0x80u, kAmbientSaved = 0x90u, kPlaceSaved = 0x40u; // in the stack frame
Fn g_solid, g_clear;
bool g_enabled = true;
unsigned long long g_rooms, g_guest, g_guestAfter;

// A light: +1 kind, +3 grey, +4 frame, +0x18 colour, +0x2C what it touches, +0x34 its place in the world's list
// A world: +0x34 the lights for everything, +0x3C those with a reach
struct Room : Guest
{
    U camera, field; // field: +0 flags, +8, +0xC, +0x10 worlds or clumps, +0x14 number of clumps, +0x18 clumps, +0x98 their lists
    U ambient, directional, character, base, cameraData, lightData;

    U flags() const { return word(ram, field); }
    U own() const { return word(ram, field + (flags() & 0x80000000u ? 0xCu : flags() & 0x40000000u ? 0x10u : 8u)); }

    bool read()
    {
        const U index = word(ram, kGp - 0x4C24u);
        ambient = word(ram, kGp - 0x4C48u);
        directional = word(ram, kGp - 0x4C44u);
        character = word(ram, kGp - 0x4C40u);
        base = index < 16u ? word(ram, kGp - 0x4C50u + 4u * index) : 0u;
        cameraData = camera + word(ram, kGp - 0x4488u);
        lightData = word(ram, kGp - 0x447Cu);
        return inRam(base, 0x44u) && inRam(cameraData, 0x10u) && canMove(word(ram, camera + 4u)) && light(ambient) && light(directional) &&
               canMove(word(ram, directional + 4u)) && ((flags() & 1u) != 0u || light(character)) && world(base) && ((flags() & 1u) == 0u || world(own()));
    }
    bool world(U w) const { return inRam(w, 0x44u) && inRam(word(ram, w + 0x34u), 8u) && inRam(word(ram, w + 0x3Cu), 8u); }
    // In a world, and touching no part: letting go of one that does is left to the guest.
    bool light(U l) const
    {
        return inRam(l, 0x3Cu) && inRam(l + lightData, 4u) && word(ram, l + 0x2Cu) == l + 0x2Cu && inRam(word(ram, l + 0x34u), 8u) &&
               inRam(word(ram, l + 0x38u), 8u) && (ram[l + 1u] < 0x80u || word(ram, l + 4u) == 0u || canMove(word(ram, l + 4u)));
    }

    // 0x4944B0
    void colour(U l, U from)
    {
        std::memmove(ram + l + 0x18u, ram + from, 16u);
        const float red = real(ram, l + 0x18u);
        ram[l + 3u] = FPU_C_EQ_S(red, real(ram, l + 0x1Cu)) && FPU_C_EQ_S(red, real(ram, l + 0x20u));
    }
    // 0x4CB7F0 (frame, matrix, 0)
    void place(U frame, U matrix)
    {
        std::memmove(ram + frame + 0x10u, ram + matrix, 64u);
        moved(frame);
    }
    // 0x49C480 and 0x49C3D0
    void takeLight(U l)
    {
        put(ram, l + lightData, 0u);
        put(ram, word(ram, l + 0x38u), word(ram, l + 0x34u));
        put(ram, word(ram, l + 0x34u) + 4u, word(ram, l + 0x38u));
    }
    void giveLight(U w, U l)
    {
        put(ram, l + lightData, w);
        const bool everywhere = ram[l + 1u] < 0x80u;
        if (const U frame = word(ram, l + 4u); !everywhere && frame != 0u)
            moved(frame);
        const U list = w + (everywhere ? 0x3Cu : 0x34u);
        put(ram, l + 0x34u, word(ram, list));
        put(ram, l + 0x38u, list);
        put(ram, word(ram, list) + 4u, l + 0x34u);
        put(ram, list, l + 0x34u);
    }
    // 0x49C1B0 and 0x49C160
    void takeCamera()
    {
        if (word(ram, cameraData + 0xCu) == 0u)
            return;
        put(ram, cameraData + 0xCu, 0u);
        put(ram, cameraData + 8u, 0u);
    }
    void giveCamera(U w)
    {
        moved(word(ram, camera + 4u));
        put(ram, cameraData + 0xCu, w);
    }

    // Colours of the scene, and into the room. False: nothing was changed.
    bool enter(U sp, U scene)
    {
        const U place0 = word(ram, directional + 4u);
        std::memcpy(ram + sp + kAmbientSaved, ram + ambient + 0x18u, 16u);
        std::memcpy(ram + sp + kDirectionalSaved, ram + directional + 0x18u, 16u);
        std::memcpy(ram + sp + kPlaceSaved, ram + place0 + 0x10u, 64u);
        colour(ambient, scene + 0x100u);
        colour(directional, scene + 0x110u);
        place(place0, scene + 0x120u);
        ram[directional + 2u] = 3u;
        if ((flags() & 1u) == 0u)
        {
            takeLight(character);
            return true;
        }
        const U w = own();
        takeCamera();
        giveCamera(w);
        takeLight(ambient);
        takeLight(directional);
        giveLight(w, ambient);
        giveLight(w, directional);
        return true;
    }
    void leaveRoom(U sp)
    {
        if (flags() & 1u)
        {
            takeLight(ambient);
            takeLight(directional);
            giveLight(base, ambient);
            giveLight(base, directional);
            takeCamera();
            giveCamera(base);
        }
        else
            giveLight(base, character);
        colour(ambient, sp + kAmbientSaved);
        colour(directional, sp + kDirectionalSaved);
        place(word(ram, directional + 4u), sp + kPlaceSaved);
        ram[directional + 2u] = 3u;
        option(3u, false);
    }
    // 0x198610
    void option(U bits, bool on) { put(ram, kGp - 0x4BD0u, on ? word(ram, kGp - 0x4BD0u) | bits : word(ram, kGp - 0x4BD0u) & ~bits); }

    bool begin(U at, bool &may)
    {
        if (!call(0x4C9D10u, at, camera))
            return false;
        may = GPR_U64(ctx, 2) != 0u;
        return true;
    }
    // Depth and fog. `at`: the first of the guest's calls.
    bool states(U at, bool fog)
    {
        option(0x40000002u, false);
        option(2u, true);
        SET_GPR_U32(ctx, 16, 0x960090u);
        if (!state(6u, 1u, at) || !state(8u, 1u, at + 0x14u))
            return false;
        if (!fog || word(ram, kGp - 0x4C1Cu) != 1u)
            return true;
        const U tone = (ram[kGp - 0x4C0Cu] << 24u) | (ram[kGp - 0x4C18u] << 16u) | (ram[kGp - 0x4C14u] << 8u) | ram[kGp - 0x4C10u];
        return state(14u, 1u, at + 0x34u) && state(15u, tone, at + 0x6Cu) && state(16u, 1u, at + 0x80u);
    }

    bool solid()
    {
        bool may = false;
        const U kind = flags();
        if (kind & 1u)
        {
            if (word(ram, field + 8u) == 0u)
                return parts(0x1A7B50u, 0x1B4478u, 0x1A88E0u, 0x1B448Cu);
            if (!begin(0x1B41A0u, may))
                return false;
            if (may && (!states(0x1B41E8u, true) || !call(0x49A250u, flags() & 0x80000000u ? 0x1B4288u : flags() & 0x40000000u ? 0x1B42ACu : 0x1B42C0u, own())))
                return false;
        }
        else
        {
            if (!begin(0x1B42F0u, may))
                return false;
            if (may)
            {
                if (!states(0x1B4338u, true))
                    return false;
                if (flags() & 0x80000000u)
                {
                    const U list = word(ram, field + 0xCu);
                    if (!(list ? call(0x1A7B50u, 0x1B43E4u, list, 1u) : call(0x1A88E0u, 0x1B43F8u, word(ram, field + 8u))))
                        return false;
                }
                else if ((flags() & 0x40000000u) && !call(0x1A88E0u, 0x1B441Cu, word(ram, field + 0x10u)))
                    return false;
            }
        }
        return parts(0x1A7B50u, 0x1B4478u, 0x1A88E0u, 0x1B448Cu);
    }

    bool clear()
    {
        bool may = false;
        if (flags() & 1u)
        {
            if (!begin(0x1B4A38u, may))
                return false;
        }
        else
        {
            if (!begin(0x1B4A68u, may))
                return false;
            if (may)
            {
                if (!states(0x1B4AB0u, false))
                    return false;
                if (flags() & 0x80000000u)
                {
                    if (const U list = word(ram, field + 0xCu); list != 0u && !call(0x1A8140u, 0x1B4AF0u, list, 1u))
                        return false;
                }
                else if (flags() & 0x40000000u)
                    if (const U clump = word(ram, field + 0x10u); clump != 0u && !call(0x1A88E0u, 0x1B4B1Cu, clump))
                        return false;
            }
        }
        return parts(0x1A8140u, 0x1B4B78u, 0u, 0u);
    }

    // The clumps of a field that has several, by their lists of parts or as they are
    bool parts(U drawList, U listAt, U drawClump, U clumpAt)
    {
        if (flags() & 0xC0000000u)
            return true;
        for (U i = 0u; i < word(ram, field + 0x14u); ++i)
        {
            SET_GPR_U64(ctx, 16, i);
            const U list = word(ram, field + 0x98u + 4u * i);
            if (list != 0u ? !call(drawList, listAt, list, 1u) : drawClump != 0u && !call(drawClump, clumpAt, word(ram, field + 0x18u + 4u * i)))
                return false;
        }
        return true;
    }
};

template <bool Solid>
void hook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    constexpr U entry = Solid ? kSolid : kClear;
    const Fn guest = Solid ? g_solid : g_clear;
    const U camera = getRegU32(ctx, 4), field = getRegU32(ctx, 5), sp = getRegU32(ctx, 29);
    if (ctx->pc != entry)
        return guest(ram, ctx, runtime);
    const U root = word(ram, kGp - 0x57B0u), lists = inRam(root, 0xCu) ? word(ram, root + 8u) : 0u;
    const U scene = inRam(lists, 0x34u) ? word(ram, lists + 0x30u) : 0u; // resource list 12
    Room room{ram, ctx, runtime, camera, field};
    if (!g_enabled || getRegU32(ctx, 28) != kGp || sp % 16u != 0u || sp < 0x3000u || sp > PS2_RAM_SIZE || !inRam(camera, 0x60u) || !inRam(field, 0x118u) ||
        word(ram, field + 0x14u) > 32u || !inRam(scene, 0x160u) || !room.read() ||
        (Solid && (room.flags() & 0xC0000001u) == 0x40000001u && room.own() == 0u))
    {
        ++g_guest;
        return guest(ram, ctx, runtime);
    }
    ++g_rooms;
    Frame frame(ram, ctx, kLayout);
    SET_GPR_U32(ctx, 17, field);
    SET_GPR_U32(ctx, 18, camera);
    if (Solid && (!room.sky(2u, 0x44u, 0x1B3E74u) || !room.sky(3u, 0x717FBu, 0x1B3E88u)))
        return;
    room.enter(frame.sp, scene);
    if (!(Solid ? room.solid() : room.clear()) || !room.call(0x4C9D00u, Solid ? 0x1B44ACu : 0x1B4B98u, camera))
        return;
    if (!room.read()) // the drawing changed something about lights or camera
    {
        ++g_guestAfter;
        return room.goOn(guest, Solid ? 0x1B44B4u : 0x1B4BA0u);
    }
    room.leaveRoom(frame.sp);
    frame.leave();
}
}

bool install(PS2Runtime &runtime)
{
    if (const char *option = std::getenv("P3FES_NATIVE_ROOMS"); option && *option == '0')
        return false;
    const auto bind = [&](U address, Fn function, Fn &original) {
        const Fn current = runtime.hasFunction(address) ? runtime.lookupFunction(address) : nullptr;
        if (!current || current == function)
            return current != nullptr;
        original = current;
        return runtime.replaceFunction(address, function);
    };
    const bool solid = bind(kSolid, &hook<true>, g_solid);
    return bind(kClear, &hook<false>, g_clear) && solid;
}

void setEnabled(bool enabled) { g_enabled = enabled; }

void logCounters() { std::fprintf(stderr, "[p3fes-native-rooms] rooms=%llu left to the guest=%llu, at the end=%llu\n", g_rooms, g_guest, g_guestAfter); }
}
