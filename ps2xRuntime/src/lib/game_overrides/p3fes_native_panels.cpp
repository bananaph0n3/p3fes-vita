#include "p3fes_native_panels.h"
#include "p3fes_guest_frame.h"

#include <cstdio>
#include <cstdlib>

namespace p3fes_native_panels
{
namespace
{
using namespace p3fes_guest;
using Fn = PS2Runtime::RecompiledFunction;
constexpr U kColour = 0x21D950u, kRectangle = 0x21D8E0u, kCorners = 0x21D890u, kStride = 0x40u, kSprite = 4u * kStride;
constexpr U kMember = 0x22DF10u, kGp = 0x7D2CF0u, kSetState = 0x960090u, kTriangle = 0x96009Cu;
constexpr Layout kMemberLayout{0x70u, 0x60u, 0u, 6u, 0u, 0u};
Fn g_guestColour, g_guestRectangle, g_guestCorners, g_guestMember;
SpriteDraw g_draw;
unsigned long long g_members, g_membersLeft, g_membersHalf;
bool g_enabled = true;
unsigned long long g_colours, g_rectangles, g_corners, g_left;
Pairs g_pairs;

// The generated code reads its source again for every corner: only the same if it does not write over it.
bool apart(U sprite, U source, U size) { return source + size <= sprite || source >= sprite + kSprite; }
bool usable(U sprite, U source, U size) { return inRam(sprite, kSprite) && source >= 0x1000u && source <= PS2_RAM_SIZE - size && apart(sprite, source, size); }

// 0x21CCA0 and 0x21CCE0: the raster of texture `index` of a resource
bool rasterOf(const uint8_t *ram, U resource, U index, U &raster)
{
    if (!inRam(resource, 8u) || index > 255u)
        return false;
    const U texture = word(ram, resource + 4u) + 0x2Cu * index;
    if (!inRam(texture, 12u) || !inRam(word(ram, texture), 12u))
        return false;
    const U at = word(ram, word(ram, texture) + 8u) + 4u * word(ram, texture + 8u);
    if (!inRam(at, 4u))
        return false;
    raster = word(ram, at);
    return true;
}

// 0x21C3F0 and 0x21C450: the resources of a fight
bool resourcesOf(const uint8_t *ram, U who, U &common, U &panel, U &own)
{
    const U all = word(ram, kGp - 0x49ECu);
    if (!inRam(all, 0x148u))
        return false;
    common = word(ram, all + 0x1Cu);
    panel = word(ram, all + 0x24u);
    own = word(ram, all + 0x24u);
    if (who == 1u)
        return (word(ram, all + 4u) & 1u) != 0u;
    const U count = word(ram, all + 0x44u);
    if (count > 64u)
        return false;
    for (U i = 0u; i < count; ++i)
        if (word(ram, all + 0x48u + 4u * i) == who)
        {
            own = word(ram, all + 0x38u + 4u * i);
            return true;
        }
    return false;
}

// The drawing of a panel up to its last call. It only sets states and draws. Every step takes the address the generated code
// comes back to after it. If a step cannot be done here nothing of it has happened, and the generated code goes on at the
// address of the step before.
struct Member
{
    uint8_t *ram;
    U panel, s0, s1, s2, s3, s5, at;

    bool state(U id, U value, U back) { return p3fes_native_frame_cuts::setStateNow(ram, id, value) && done(back); }
    bool sky(U id, U value, U back) { return p3fes_native_frame_cuts::setSkyStateNow(ram, id, value) && done(back); }
    bool texture(U resource, U index, U back)
    {
        U raster;
        return rasterOf(ram, resource, index, raster) && p3fes_native_frame_cuts::setTextureNow(ram, raster) && done(back);
    }
    void sprite(U offset, U back) { g_draw(ram, panel + offset); done(back); }
    bool done(U back) { at = back; return true; }
    // 0x71801 and 0x48: the darkening part of a sprite, else 0x717FB and 0x44
    bool usual(U first, U second) { return sky(3u, 0x717FBu, first) && sky(2u, 0x44u, second); }
    bool dark(U first, U second) { return sky(3u, 0x71801u, first) && sky(2u, 0x48u, second); }

    bool run()
    {
        if (!state(20u, 2u, 0x22DFA4u) || !state(8u, 0u, 0x22DFB8u) || !state(6u, 0u, 0x22DFCCu) || !texture(s1, 1u, 0x22DFFCu))
            return false;
        const U flags = word(ram, panel);
        const bool lit = (flags & 0x20u) != 0u && ((flags & 4u) == 0u || word(ram, panel + 0x830u) != 8u);
        const bool second = lit || (flags & 0x108u) != 0u;
        if ((flags & 0x20u) != 0u)
        {
            if (!usual(0x22E020u, 0x22E030u))
                return false;
            s5 = kTriangle;
            sprite(0x310u, 0x22E078u);
            if (lit)
            {
                if (!dark(0x22E0ACu, 0x22E0BCu))
                    return false;
                sprite(0x410u, 0x22E104u);
            }
        }
        if (!usual(0x22E118u, 0x22E128u))
            return false;
        s5 = kTriangle;
        sprite(0x110u, 0x22E170u);
        if (second)
        {
            if (!dark(0x22E1C8u, 0x22E1D8u))
                return false;
            sprite(0x210u, 0x22E220u);
        }
        if (!usual(0x22E234u, 0x22E244u) || !texture(s1, 0u, 0x22E27Cu))
            return false;
        s5 = kSetState;
        s1 = kTriangle;
        sprite(0x10u, 0x22E2C4u);
        if (!texture(s3, 10u, 0x22E2F4u))
            return false;
        sprite(0x630u, 0x22E334u);
        if (second)
        {
            if (!dark(0x22E38Cu, 0x22E39Cu))
                return false;
            sprite(0x730u, 0x22E3E4u);
        }
        if (!usual(0x22E3F8u, 0x22E408u) || !texture(s3, 0u, 0x22E440u))
            return false;
        for (U i = 0u; i < 6u; ++i)
            sprite(0x860u + 0x100u * i, 0x22E488u + 0x40u * i);
        if (!texture(s2, 2u, 0x22E5F8u))
            return false;
        sprite(0xE60u, 0x22E638u);
        if (!texture(s2, 3u, 0x22E668u))
            return false;
        sprite(0xF60u, 0x22E6A8u);
        if ((flags & 2u) != 0u)
        {
            constexpr U sign[6] = {0u, 13u, 12u, 14u, 15u, 16u}; // 0x22E850
            const U kind = word(ram, panel + 0x528u);
            if (kind - 1u > 4u || !texture(s3, sign[kind], 0x22E6F4u))
                return false;
            s0 = kTriangle;
            sprite(0x530u, 0x22E738u);
        }
        return true;
    }
};

void member(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U panel = getRegU32(ctx, 4), sp = getRegU32(ctx, 29);
    U common, fight, own;
    if (!g_enabled || g_draw == nullptr || ctx->pc != kMember || getRegU32(ctx, 28) != kGp || !inRam(panel, 0x1060u) || (word(ram, panel) & 1u) == 0u ||
        sp % 16u != 0u || sp < 0x3000u || sp > PS2_RAM_SIZE || word(ram, kSetState) != 0x4D6B90u || word(ram, kTriangle) != 0x4ECCE0u ||
        !p3fes_native_frame_cuts::statesNow() || !resourcesOf(ram, half(ram, panel + 4u), common, fight, own))
    {
        g_membersLeft += ctx->pc == kMember;
        return g_guestMember(ram, ctx, runtime);
    }
    ++g_members;
    Frame frame(ram, ctx, kMemberLayout);
    Member m{ram, panel, kSetState, own, fight, common, getRegU32(ctx, 21), 0u};
    const bool all = m.run();
    Guest guest{ram, ctx, runtime};
    const bool last = all && (word(ram, panel) & 4u) != 0u;
    if (!all || last)
    {
        SET_GPR_U32(ctx, 16, m.s0);
        SET_GPR_U32(ctx, 17, m.s1);
        SET_GPR_U32(ctx, 18, m.s2);
        SET_GPR_U32(ctx, 19, m.s3);
        SET_GPR_U32(ctx, 20, panel);
        SET_GPR_U32(ctx, 21, m.s5);
        if (!all)
        {
            ++g_membersHalf;
            if (m.at != 0u)
                return guest.goOn(g_guestMember, m.at);
            frame.leave(); // not even the first step: nothing has happened yet
            ctx->pc = kMember;
            return g_guestMember(ram, ctx, runtime);
        }
        if (!guest.call(0x232EA0u, 0x22E74Cu, panel))
            return;
    }
    frame.leave();
}

void colour(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U sprite = getRegU32(ctx, 4), source = getRegU32(ctx, 5);
    if (!g_enabled || ctx->pc != kColour || !usable(sprite, source, 4u))
    {
        ++g_left;
        return g_guestColour(ram, ctx, runtime);
    }
    ++g_colours;
    const float rgba[4] = {static_cast<float>(ram[source]), static_cast<float>(ram[source + 1u]), static_cast<float>(ram[source + 2u]), static_cast<float>(ram[source + 3u])};
    for (U i = 0u; i < 4u; ++i)
        std::memcpy(ram + sprite + 0x20u + kStride * i, rgba, 16u);
    ctx->pc = getRegU32(ctx, 31);
}

void rectangle(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U sprite = getRegU32(ctx, 4), source = getRegU32(ctx, 5);
    if (!g_enabled || ctx->pc != kRectangle || source % 4u != 0u || !usable(sprite, source, 16u))
    {
        ++g_left;
        return g_guestRectangle(ram, ctx, runtime);
    }
    ++g_rectangles;
    U left, top;
    std::memcpy(&left, ram + source, 4u); // copied as bits, like the guest
    std::memcpy(&top, ram + source + 4u, 4u);
    const float right = FPU_ADD_S(real(ram, source), real(ram, source + 8u)), bottom = FPU_ADD_S(real(ram, source + 4u), real(ram, source + 0xCu));
    put(ram, sprite, left);
    put(ram, sprite + 4u, top);
    put(ram, sprite + 0x40u, right);
    put(ram, sprite + 0x44u, top);
    put(ram, sprite + 0x80u, right);
    put(ram, sprite + 0x84u, bottom);
    put(ram, sprite + 0xC0u, left);
    put(ram, sprite + 0xC4u, bottom);
    ctx->pc = getRegU32(ctx, 31);
}

void corners(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U sprite = getRegU32(ctx, 4), source = getRegU32(ctx, 5);
    if (!g_enabled || ctx->pc != kCorners || source % 4u != 0u || !usable(sprite, source, 32u))
    {
        ++g_left;
        return g_guestCorners(ram, ctx, runtime);
    }
    ++g_corners;
    for (U i = 0u; i < 4u; ++i)
    {
        put(ram, sprite + kStride * i, word(ram, source + 8u * i));
        put(ram, sprite + kStride * i + 4u, word(ram, source + 8u * i + 4u));
    }
    ctx->pc = getRegU32(ctx, 31);
}
}

bool install(PS2Runtime &runtime)
{
    const char *v = std::getenv("P3FES_NATIVE_PANELS");
    g_enabled = !v || *v != '0';
    if (!runtime.hasFunction(kColour) || !runtime.hasFunction(kRectangle) || !runtime.hasFunction(kCorners) || !runtime.hasFunction(kMember))
        return g_enabled = false;
    g_guestMember = runtime.lookupFunction(kMember);
    g_guestColour = runtime.lookupFunction(kColour);
    g_guestRectangle = runtime.lookupFunction(kRectangle);
    g_guestCorners = runtime.lookupFunction(kCorners);
    return runtime.replaceFunction(kColour, &colour) && runtime.replaceFunction(kRectangle, &rectangle) && runtime.replaceFunction(kCorners, &corners) &&
           runtime.replaceFunction(kMember, &member);
}

void setEnabled(bool enabled) { g_enabled = enabled; }
bool spritePairs() { return g_enabled; }
void setSpriteDraw(SpriteDraw draw) { g_draw = draw; }
Pairs &pairs() { return g_pairs; }

void logCounters()
{
    if (g_colours + g_rectangles + g_corners + g_left + g_pairs.first + g_members + g_membersLeft == 0u)
        return;
    std::fprintf(stderr, "[p3fes-native-panels] colours=%llu rectangles=%llu corners=%llu left=%llu | triangles (0,1,2)=%llu joined=%llu apart=%llu whole sprites=%llu | "
                         "party panels=%llu left=%llu handed over=%llu\n",
                 g_colours, g_rectangles, g_corners, g_left, static_cast<unsigned long long>(g_pairs.first),
                 static_cast<unsigned long long>(g_pairs.joined), static_cast<unsigned long long>(g_pairs.apart),
                 static_cast<unsigned long long>(g_pairs.whole), g_members, g_membersLeft, g_membersHalf);
    g_colours = g_rectangles = g_corners = g_left = g_members = g_membersLeft = g_membersHalf = 0u;
    g_pairs = {};
}
}
