#include "p3fes_native_haze.h"
#include "p3fes_native_frame_cuts.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace p3fes_native_haze
{
namespace
{
using U = uint32_t;
using Fn = PS2Runtime::RecompiledFunction;
constexpr U kGp = 0x7D2CF0u, kSprite = 0x348DA0u, kSin = 0x52E878u, kCos = 0x52E6D8u;
constexpr U kSetState = 0x960090u, kDrawIndexed = 0x9600A4u, kDepth = 0x960088u, kIndices = 0x69CB80u;
constexpr U kPicture = 0x957BA8u, kPictureWidth = 0x957BACu, kPictureHeight = 0x957BB0u;
constexpr U kAlpha = kGp - 0x4288u, kTest = kGp - 0x42B0u;
constexpr U kRecord = 0x34u;
// The three lists: entry, where the loop looks at the next sprite, where it goes on after one.
struct List { U entry, look, after; Fn guest; };
List g_lists[3]{{0x34ABC0u, 0x34AC10u, 0x34AC38u, nullptr}, {0x34A1D0u, 0x34A220u, 0x34A248u, nullptr}, {0x34A590u, 0x34A5E0u, 0x34A614u, nullptr}};
Draw g_draw{};
bool g_enabled = true;
unsigned long long g_calls, g_sprites, g_pictures, g_left, g_leftInside;

U word(const uint8_t *ram, U a) { U v; std::memcpy(&v, ram + a, 4u); return v; }
uint64_t dword(const uint8_t *ram, U a) { uint64_t v; std::memcpy(&v, ram + a, 8u); return v; }
float real(const uint8_t *ram, U a) { float v; std::memcpy(&v, ram + a, 4u); return v; }
void put(uint8_t *ram, U a, U v) { std::memcpy(ram + a, &v, 4u); }
void put(uint8_t *ram, U a, float v) { std::memcpy(ram + a, &v, 4u); }
void put64(uint8_t *ram, U a, uint64_t v) { std::memcpy(ram + a, &v, 8u); }
bool inRam(U a, U size) { return a >= 0x1000u && a % 4u == 0u && a <= PS2_RAM_SIZE - size; }

// 0x4D7F60 (2, value) and (3, value) without the packet
void setAlpha(uint8_t *ram, U value) { put64(ram, kAlpha, (value & 0xFFu) | (uint64_t(value & 0xFF000000u) << 8u)); }
void setTest(uint8_t *ram) { const uint16_t v = 0x1001u; std::memcpy(ram + kTest, &v, 2u); }

// Sine and cosine by the game's own functions. A sprite keeps its angle, so they are asked once for each.
struct Turn { U angle; bool known; float cosine, sine; };
Turn g_turns[64];

float ask(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime, U function, float angle)
{
    constexpr U back = 0x34867Cu;
    SET_GPR_U32(ctx, 31, back);
    ctx->f[12] = angle;
    ctx->pc = function;
    do
        runtime->lookupFunction(ctx->pc)(ram, ctx, runtime);
    while (ctx->pc != back && runtime->hasFunction(ctx->pc) && !runtime->isStopRequested());
    return ctx->f[0];
}

const Turn &turn(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime, float angle)
{
    const U bits = ps2FloatBits(angle);
    Turn &t = g_turns[(bits * 0x9E3779B1u) >> 26u];
    if (!t.known || t.angle != bits)
    {
        const auto sp = ctx->r[29], back = ctx->r[31];
        SET_GPR_U32(ctx, 29, getRegU32(ctx, 29) - 0x330u);
        t.cosine = ask(ram, ctx, runtime, kCos, angle);
        t.sine = ask(ram, ctx, runtime, kSin, angle);
        ctx->r[29] = sp;
        ctx->r[31] = back;
        t.angle = bits;
        t.known = true;
    }
    return t;
}

// 0x348340: where in the picture the corners of the second pass lie. False: nothing to see. `s`: the sprite from its colour on.
bool corners(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime, U s, float width, float height, float (&uv)[4][2])
{
    const float x1 = real(ram, s + 0x18u), y1 = real(ram, s + 0x1Cu), x2 = real(ram, s + 0x20u), y2 = real(ram, s + 0x24u);
    if (!FPU_C_OLE_S(x1, 640.0f) || !FPU_C_OLE_S(y1, 448.0f) || FPU_C_OLT_S(x2, 0.0f) || FPU_C_OLT_S(y2, 0.0f))
        return false;
    const float scale = real(ram, s + 0xCu), cu = FPU_DIV_S(real(ram, s + 0x10u), width), cv = FPU_DIV_S(real(ram, s + 0x14u), height);
    const float left = FPU_MUL_S(scale, FPU_SUB_S(FPU_DIV_S(x1, width), cu)), top = FPU_MUL_S(scale, FPU_SUB_S(FPU_DIV_S(y1, height), cv));
    const float right = FPU_MUL_S(scale, FPU_SUB_S(FPU_DIV_S(x2, width), cu)), bottom = FPU_MUL_S(scale, FPU_SUB_S(FPU_DIV_S(y2, height), cv));
    const float across = FPU_ABS_S(FPU_SUB_S(left, right)), down = FPU_ABS_S(FPU_SUB_S(top, bottom));
    if (FPU_C_OLE_S(across, 0.0f) || FPU_C_OLE_S(down, 0.0f) || !FPU_C_OLT_S(across, 7.0f) || !FPU_C_OLT_S(down, 7.0f))
        return false;
    const float angle = real(ram, s + 8u);
    if (FPU_C_EQ_S(0.0f, angle))
    {
        uv[0][0] = uv[1][0] = FPU_ADD_S(left, cu);
        uv[2][0] = uv[3][0] = FPU_ADD_S(right, cu);
        uv[0][1] = uv[3][1] = FPU_ADD_S(top, cv);
        uv[1][1] = uv[2][1] = FPU_ADD_S(bottom, cv);
        return true;
    }
    const Turn &t = turn(ram, ctx, runtime, angle);
    const float topSin = FPU_MUL_S(top, t.sine), topCos = FPU_MUL_S(top, t.cosine), bottomSin = FPU_MUL_S(bottom, t.sine), bottomCos = FPU_MUL_S(bottom, t.cosine);
    const float leftCos = FPU_MUL_S(left, t.cosine), leftSin = FPU_MUL_S(left, t.sine), rightCos = FPU_MUL_S(right, t.cosine), rightSin = FPU_MUL_S(right, t.sine);
    uv[0][0] = FPU_ADD_S(cu, FPU_SUB_S(leftCos, topSin));
    uv[0][1] = FPU_ADD_S(cv, FPU_ADD_S(leftSin, topCos));
    uv[1][0] = FPU_ADD_S(cu, FPU_SUB_S(leftCos, bottomSin));
    uv[1][1] = FPU_ADD_S(cv, FPU_ADD_S(leftSin, bottomCos));
    uv[2][0] = FPU_ADD_S(cu, FPU_SUB_S(rightCos, bottomSin));
    uv[2][1] = FPU_ADD_S(cv, FPU_ADD_S(rightSin, bottomCos));
    uv[3][0] = FPU_ADD_S(cu, FPU_SUB_S(rightCos, topSin));
    uv[3][1] = FPU_ADD_S(cv, FPU_ADD_S(rightSin, topCos));
    return true;
}

bool finite(const float (&xy)[4][2])
{
    U odd = 0u;
    for (const auto &p : xy)
        for (const float v : p)
            odd |= (ps2FloatBits(v) & 0x7F800000u) == 0x7F800000u;
    return odd == 0u;
}

struct Walk
{
    const List &list;
    uint8_t *ram;
    R5900Context *ctx;
    PS2Runtime *runtime;
    U first, count, texture;

    bool live(U sprite) const
    {
        if (ram[sprite + 0xFu] == 0u)
            return false;
        return list.entry == 0x34A590u ? !FPU_C_OLT_S(real(ram, sprite), 0.0f) : word(ram, sprite) == 0u;
    }

    // The guest goes on with sprite n inside 0x348DA0 at `at`, for which registers and stack are as the guest code keeps them.
    // After that the guest's loop does the rest.
    void leave(U n, U at, U saved, const float (*xy)[2], const float (*uv)[2])
    {
        ++g_leftInside;
        const U sprite = first + n * kRecord;
        const U frame = getRegU32(ctx, 29) - 0x50u, inner = frame - 0x250u;
        std::memcpy(ram + frame + 0x40u, &ctx->r[31], 8u);
        for (U i = 0u; i < 4u; ++i)
            std::memcpy(ram + frame + 16u * i, &ctx->r[16u + i], 16u);
        SET_GPR_U32(ctx, 16, texture);
        SET_GPR_U32(ctx, 17, sprite);
        SET_GPR_U32(ctx, 18, count);
        SET_GPR_U64(ctx, 19, n);
        SET_GPR_U32(ctx, 31, list.after);
        std::memcpy(ram + inner + 0x30u, &ctx->r[31], 8u);
        for (U i = 0u; i < 3u; ++i)
            std::memcpy(ram + inner + 16u * i, &ctx->r[16u + i], 16u);
        put(ram, inner + 0x24Cu, saved);
        if (uv)
        {
            const float near = FPU_DIV_S(1.0f, real(ram, word(ram, kGp - 0x4C30u) + 0x80u));
            for (U i = 0u; i < 4u; ++i)
            {
                const U v = inner + 0x40u + 64u * i;
                put(ram, v, xy[i][0]);
                put(ram, v + 4u, xy[i][1]);
                put(ram, v + 8u, real(ram, kDepth));
                put(ram, v + 0x10u, uv[i][0]);
                put(ram, v + 0x14u, uv[i][1]);
                put(ram, v + 0x18u, near);
                for (U c = 0u; c < 4u; ++c)
                    put(ram, v + 0x20u + 4u * c, static_cast<float>(ram[sprite + 0xCu + c]));
            }
        }
        SET_GPR_U32(ctx, 2, 1u);
        SET_GPR_U32(ctx, 16, uv ? kDrawIndexed : texture);
        SET_GPR_U32(ctx, 17, kSetState);
        SET_GPR_U32(ctx, 18, sprite + 8u);
        SET_GPR_U32(ctx, 29, inner);
        ctx->pc = at;
        runtime->lookupFunction(kSprite)(ram, ctx, runtime);
        if (ctx->pc == list.after)
            list.guest(ram, ctx, runtime);
    }

    // False: nothing was changed, the guest does it all.
    bool run(const uint8_t (&order)[6])
    {
        U n = 0u;
        while (n < count && !live(first + n * kRecord))
            ++n;
        if (n == count)
            return true;
        const U shape = word(ram, texture), picture = word(ram, kPicture);
        if (!inRam(shape, 0x34u) || (ram[shape + 0x20u] & 7u) != 4u || picture == shape)
            return false;
        const float width = real(ram, kPictureWidth), height = real(ram, kPictureHeight);
        const uint64_t alpha = dword(ram, kAlpha);
        const U saved = static_cast<U>(alpha & 0xFFu) | (static_cast<U>(alpha >> 8u) & 0xFF000000u);
        if (!p3fes_native_frame_cuts::setTextureNow(ram, shape))
            return false;
        setAlpha(ram, 0x44u);
        setTest(ram);
        if (!g_draw.prepare(ram, 0, true))
        {
            leave(n, 0x348DE8u, saved, nullptr, nullptr);
            return true;
        }
        static constexpr float whole[4][2]{{0.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 0.0f}};
        bool showing = false;
        U pictures = 0u;
        for (; n < count; ++n)
        {
            const U sprite = first + n * kRecord, s = sprite + 0xCu;
            __builtin_prefetch(ram + sprite + 2u * kRecord);
            if (!live(sprite))
                continue;
            ++g_sprites;
            const float x1 = real(ram, s + 0x18u), y1 = real(ram, s + 0x1Cu), x2 = real(ram, s + 0x20u), y2 = real(ram, s + 0x24u);
            const float xy[4][2]{{x1, y1}, {x1, y2}, {x2, y2}, {x2, y1}};
            const U colour = word(ram, s);
            const bool drawn = finite(xy); // the renderer leaves out a draw with a corner that is no number
            if (drawn)
                g_draw.submit(0, xy, whole, colour, order);
            float uv[4][2];
            showing = corners(ram, ctx, runtime, s, width, height, uv);
            if (!showing)
                continue;
            ++g_pictures;
            if (++pictures == 1u)
            {
                setAlpha(ram, saved | 0x10u);
                const bool bound = p3fes_native_frame_cuts::setTextureNow(ram, picture);
                setTest(ram);
                if (!bound || !g_draw.prepare(ram, 1, false))
                {
                    leave(n, 0x348E7Cu, saved, xy, uv);
                    return true;
                }
            }
            else if (pictures == 2u)
            {
                // Going from one texture to the other and back again clears one word more than the first time.
                p3fes_native_frame_cuts::setTextureNow(ram, shape);
                p3fes_native_frame_cuts::setTextureNow(ram, picture);
                setTest(ram);
            }
            if (drawn)
                g_draw.submit(1, xy, uv, colour, order);
        }
        // As the last sprite leaves it
        if (pictures != 0u && !showing)
        {
            p3fes_native_frame_cuts::setTextureNow(ram, shape);
            setTest(ram);
        }
        setAlpha(ram, saved);
        SET_GPR_U32(ctx, 2, 1u);
        return true;
    }
};

bool indices(const uint8_t *ram, uint8_t (&order)[6])
{
    U used = 0u;
    for (U i = 0u; i < 6u; ++i)
    {
        uint16_t v;
        std::memcpy(&v, ram + kIndices + 2u * i, 2u);
        if (v > 3u)
            return false;
        order[i] = static_cast<uint8_t>(v);
        used |= 1u << v;
    }
    return used == 15u;
}

bool native(const List &list, uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U effect = getRegU32(ctx, 4), sp = getRegU32(ctx, 29);
    if (!g_enabled || ctx->pc != list.entry || getRegU32(ctx, 28) != kGp || !inRam(effect, 0x2Cu) || sp % 16u != 0u || sp < 0x3000u || sp > PS2_RAM_SIZE)
        return false;
    const U sprites = word(ram, effect + 0x20u), settings = word(ram, effect + 0x24u), look = word(ram, effect + 0x28u);
    if (!inRam(settings, 0xD0u))
        return false;
    if ((word(ram, settings + 0xCCu) & 0xFF000000u) == 0u)
        return true; // cannot be seen at all
    const U count = word(ram, settings + 0xC0u), camera = word(ram, kGp - 0x4C30u);
    if (count > 1024u || !inRam(look, 12u) || !inRam(sprites, kRecord * 1024u) || !inRam(camera, 0x84u))
        return false;
    const U texture = word(ram, look + 8u);
    uint8_t order[6];
    if (!inRam(texture, 4u) || word(ram, kSetState) != 0x4D6B90u || word(ram, kDrawIndexed) != 0x4EEB50u || !indices(ram, order) ||
        ps2FloatIsZero(real(ram, kPictureWidth)) || ps2FloatIsZero(real(ram, kPictureHeight)) || !p3fes_native_frame_cuts::statesNow())
        return false;
    Walk walk{list, ram, ctx, runtime, sprites, count, texture};
    return walk.run(order);
}

template <int Index>
void hook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const List &list = g_lists[Index];
    const U entrySp = getRegU32(ctx, 29);
    ++g_calls;
    const unsigned long long inside = g_leftInside;
    if (!native(list, ram, ctx, runtime))
    {
        ++g_left;
        return list.guest(ram, ctx, runtime);
    }
    if (g_leftInside != inside)
        return; // the guest finished it, or waits in the middle
    SET_GPR_U32(ctx, 29, entrySp);
    ctx->pc = getRegU32(ctx, 31);
}
}

bool bindGsRaster(uint8_t *ram, U raster)
{
    constexpr U flagsAt = kGp - 0x4F30u, current = kGp - 0x4234u, seeThrough = kGp - 0x4238u, other = kGp - 0x423Cu, plugin = kGp - 0x4248u, tex1 = kGp - 0x4290u;
    constexpr U cacheOn = 0x77F200u, places = 0x77F214u, skyRaster = 0x77F224u, skyFlags = 0x77F228u, place = 0x77F22Cu;
    const U more = raster + word(ram, plugin);
    if (!inRam(raster, 0x34u) || !inRam(more, 0x5Cu) || (ram[raster + 0x20u] & 7u) == 2u)
        return false;
    const U slot = word(ram, more + 0x58u);
    // No place yet or none at all, or more than the number of small copies in that byte.
    if (slot == 0u || !inRam(slot, 8u) || (ram[more + 0x16u] & ~0x1Cu) != 0u)
        return false;
    const bool cached = word(ram, cacheOn) != 0u;
    const bool same = word(ram, skyRaster) == raster;
    if (same && (word(ram, skyFlags) != 0u))
        return false;
    if (cached)
    {
        const U block = word(ram, slot + 4u) >> 6u;
        put(ram, more + 8u, (word(ram, more + 8u) & 0xFFFFC000u) | (block & 0x3FFFu));
        put(ram, more + 0xCu, (word(ram, more + 0xCu) & 0xFFF8001Fu) | (((block + word(ram, more + 0x10u)) & 0x3FFFu) << 5u));
    }
    if (!same)
    {
        if (cached)
            put(ram, place, static_cast<U>(static_cast<int32_t>(slot - word(ram, places)) / 12));
        put(ram, skyRaster, raster);
        put(ram, skyFlags, 0u);
        if (ram[more + 0x17u] == 0u && word(ram, kGp - 0x41D8u) == 0u && cached)
            put(ram, kGp - 0x4338u, 0u);
        const U shape = ram[more + 0x14u] | (ram[more + 0x15u] << 8u);
        put64(ram, tex1, (dword(ram, tex1) & 0xFFFFF000FFE7FDE3ull) | (uint64_t(shape & 0xFFFu) << 32u) | ((shape >> 12u & 3u) << 19u) | ram[more + 0x16u]);
        put(ram, kGp - 0x41D8u, 0u);
    }
    put(ram, current, raster);
    const bool textured = (ram[raster + 0x23u] & 0xFu) != 6u;
    uint64_t flags = dword(ram, flagsAt) | 0x10u, test = dword(ram, kTest);
    flags = textured || word(ram, other) != 0u ? flags | 0x40u : flags & ~0x40ull;
    put64(ram, flagsAt, flags);
    put(ram, seeThrough, textured ? 1u : 0u);
    put64(ram, kTest, (test & ~1ull) | (textured ? 1u : 0u));
    return true;
}

bool install(PS2Runtime &runtime, const Draw &draw)
{
    if (const char *option = std::getenv("P3FES_NATIVE_HAZE"); (option && *option == '0') || !draw.prepare || !draw.submit)
        return false;
    g_draw = draw;
    static constexpr Fn hooks[3]{&hook<0>, &hook<1>, &hook<2>};
    bool all = true;
    for (int i = 0; i < 3; ++i)
    {
        const Fn current = runtime.hasFunction(g_lists[i].entry) ? runtime.lookupFunction(g_lists[i].entry) : nullptr;
        if (current == hooks[i])
            continue;
        if (current)
            g_lists[i].guest = current;
        all = current && runtime.replaceFunction(g_lists[i].entry, hooks[i]) && all;
    }
    return all;
}

void setEnabled(bool enabled) { g_enabled = enabled; }

void logCounters()
{
    std::fprintf(stderr, "[p3fes-native-haze] calls=%llu sprites=%llu with picture=%llu left to the guest=%llu, in the middle=%llu\n", g_calls, g_sprites,
                 g_pictures, g_left, g_leftInside);
}
}
