#include "p3fes_native_shadows.h"
#include "p3fes_guest_frame.h"
#include "p3fes_native_ui.h"

#include <cstdio>
#include <cstdlib>

namespace p3fes_native_shadows
{
namespace
{
using namespace p3fes_guest;
using Fn = PS2Runtime::RecompiledFunction;
constexpr U kGp = 0x7D2CF0u, kMap = 0x19C4B0u, kStrip = 0x1997E0u, kReceiver = 0x19AB80u, kTriangle = 0x19A420u;
constexpr U kSetState = 0x960090u, kNear = 0x960088u;
Fn g_map, g_strip, g_receiver, g_triangle;
bool g_enabled = true;
unsigned long long g_maps, g_guestMaps, g_strips, g_guestStrips, g_receivers, g_guestReceivers, g_triangles, g_kept, g_guestTriangles;

bool ours(const R5900Context *ctx, U entry) { return g_enabled && ctx->pc == entry && getRegU32(ctx, 28) == kGp; }
bool goodStack(const R5900Context *ctx) { const U sp = getRegU32(ctx, 29); return sp % 16u == 0u && sp >= 0x3000u && sp <= PS2_RAM_SIZE; }

struct Matrix { __m128 column[4]; };
Matrix matrix(const uint8_t *ram, U a)
{
    Matrix m;
    for (U i = 0u; i < 4u; ++i)
        m.column[i] = _mm_loadu_ps(reinterpret_cast<const float *>(ram + a + 16u * i));
    return m;
}
// 0x4E3F20 for one point
void transform(const Matrix &m, const float (&in)[3], float (&out)[3])
{
    __m128 sum = PS2_VMUL(m.column[0], _mm_set1_ps(in[0]));
    sum = PS2_VADD(sum, PS2_VMUL(m.column[1], _mm_set1_ps(in[1])));
    sum = PS2_VADD(sum, PS2_VMUL(m.column[2], _mm_set1_ps(in[2])));
    sum = PS2_VADD(sum, PS2_VMUL(m.column[3], _mm_set1_ps(1.0f)));
    float all[4];
    _mm_storeu_ps(all, sum);
    std::memcpy(out, all, 12u);
}

// Surface: vertices of 0x24 bytes (+0 place, +0xC colour, +0x1C and +0x20 place in the picture), +0x5460 how many, +0x5470
// direction of the light, +0x5480 from the world to the picture, +0x54C0 strength, +0x54C4 fade with the height, +0x54C8 full ones
constexpr U kCount = 0x5460u, kLight = 0x5470u, kToPicture = 0x5480u, kStrength = 0x54C0u, kFade = 0x54C4u, kFull = 0x54C8u;

// True: done. False: a case for the guest, nothing was changed.
bool triangle(uint8_t *ram, R5900Context *ctx)
{
    const U hit = getRegU32(ctx, 5), order = getRegU32(ctx, 6);
    if (!inRam(hit, 0x28u) || !inRam(order, 12u))
        return false;
    const U surface = word(ram, order + 4u), atomic = word(ram, order + 8u);
    if (!inRam(surface, 0x54CCu) || surface % 16u != 0u || !inRam(atomic, 8u))
        return false;
    // A place in the world that is old is worked out by the guest, whatever becomes of the triangle.
    const U frame = word(ram, atomic + 4u), vectors = 0x960070u + word(ram, kGp - 0x43E0u);
    float one;
    std::memcpy(&one, reinterpret_cast<const uint8_t *>(&ctx->vu0_vf[0]) + 12u, 4u);
    if (!inRam(frame, 0xA4u) || frame % 16u != 0u || !inRam(word(ram, frame + 0xA0u), 4u) || (ram[word(ram, frame + 0xA0u) + 3u] & 1u) != 0u ||
        !inRam(vectors, 0x10u) || word(ram, vectors + 0xCu) != 0x4E3F20u || one != 1.0f)
        return false;
    ++g_triangles;
    float normal[3], light[3];
    std::memcpy(normal, ram + hit, 12u);
    std::memcpy(light, ram + surface + kLight, 12u);
    // Seen from behind by the light
    if (!FPU_C_OLE_S(FPU_ADD_S(FPU_ADD_S(FPU_MUL_S(normal[1], light[1]), FPU_MUL_S(normal[0], light[0])), FPU_MUL_S(normal[2], light[2])), 0.0f))
        return true;
    const Matrix toWorld = matrix(ram, frame + 0x50u), toPicture = matrix(ram, surface + kToPicture);
    float place[3][3], seen[3][3];
    for (U i = 0u; i < 3u; ++i)
    {
        const U corner = word(ram, hit + 0x1Cu + 4u * i);
        if (!inRam(corner, 12u))
            return false;
        float own[3];
        std::memcpy(own, ram + corner, 12u);
        transform(toWorld, own, place[i]);
        transform(toPicture, place[i], seen[i]);
    }
    // All of it beside the picture, or above the character
    const auto below = [&](U axis) { return FPU_C_OLT_S(seen[0][axis], 0.0f) && FPU_C_OLT_S(seen[1][axis], 0.0f) && FPU_C_OLT_S(seen[2][axis], 0.0f); };
    const auto beyond = [&](U axis) { return !FPU_C_OLE_S(seen[0][axis], 1.0f) && !FPU_C_OLE_S(seen[1][axis], 1.0f) && !FPU_C_OLE_S(seen[2][axis], 1.0f); };
    if (below(2u) || below(0u) || beyond(0u) || below(1u) || beyond(1u))
        return true;
    const U count = word(ram, surface + kCount);
    if (count >= 0x256u || word(ram, surface + kFade) != 0u)
        return false;
    ++g_kept;
    const float lift[3]{FPU_MUL_S(1.5f, normal[0]), FPU_MUL_S(1.5f, normal[1]), FPU_MUL_S(1.5f, normal[2])};
    const U colour = ram[surface + kStrength] * 0x01010101u;
    U vertex = surface + 0x24u * count;
    for (U i = 0u; i < 3u; ++i, vertex += 0x24u)
    {
        for (U axis = 0u; axis < 3u; ++axis)
            put(ram, vertex + 4u * axis, FPU_ADD_S(place[i][axis], lift[axis]));
        put(ram, vertex + 0xCu, colour);
        put(ram, vertex + 0x1Cu, seen[i][0]);
        put(ram, vertex + 0x20u, seen[i][1]);
    }
    put(ram, surface + kCount, count + 3u);
    return true;
}

void triangleHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (!ours(ctx, kTriangle) || !triangle(ram, ctx))
    {
        g_guestTriangles += ctx->pc == kTriangle;
        return g_triangle(ram, ctx, runtime);
    }
    ctx->r[2] = ctx->r[5];
    ctx->pc = getRegU32(ctx, 31);
}

// A strip of the picture without a texture, upper and lower colour. False: the guest has to draw it.
bool strip(uint8_t *ram, float x0, float y0, float x1, float y1, float z, U upper, U lower)
{
    if (!p3fes_native_ui::g_sinks.im2dQuad || word(ram, 0x9600A0u) != 0x4EDBA0u || (word(ram, kGp - 0x4F30u) & 0x10u) != 0u)
        return false;
    const uint8_t *u = ram + upper, *l = ram + lower;
    const auto corner = [z](float x, float y, const uint8_t *c) {
        return p3fes_native_ui::Im2DVertexF{x, y, z, 0.0f, 0.0f, static_cast<float>(c[0]), static_cast<float>(c[1]), static_cast<float>(c[2]), static_cast<float>(c[3])};
    };
    const p3fes_native_ui::Im2DVertexF quad[4]{corner(x0, y0, u), corner(x0, y1, l), corner(x1, y0, u), corner(x1, y1, l)};
    if (!p3fes_native_ui::g_sinks.im2dQuad(ram, quad))
        return false;
    ++g_strips;
    return true;
}

void stripHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U upper = getRegU32(ctx, 4), lower = getRegU32(ctx, 5);
    if (!ours(ctx, kStrip) || !inRam(upper, 4u) || !inRam(lower, 4u) || !strip(ram, ctx->f[12], ctx->f[13], ctx->f[14], ctx->f[15], ctx->f[16], upper, lower))
    {
        g_guestStrips += ctx->pc == kStrip;
        return g_strip(ram, ctx, runtime);
    }
    SET_GPR_U32(ctx, 2, 1u);
    ctx->pc = getRegU32(ctx, 31);
}

struct Scene : Guest
{
    // The game's things by kind and by number (0x3B5D50, 0x3B5D10). `good` turns false where the lists cannot be read.
    U first(U kind) const
    {
        const U root = word(ram, kGp - 0x57B0u), lists = inRam(root, 12u) ? word(ram, root + 8u) : 0u;
        return inRam(lists, 0x58u) ? word(ram, lists + 4u * kind) : 0u;
    }
    U thing(U number, bool &good) const
    {
        const U kind = number >> 10u;
        if (kind == 0u || kind >= 0x16u)
            return 0u;
        U n = 0u;
        for (U at = first(kind); at != 0u; at = word(ram, at + 0xF8u))
        {
            if (!inRam(at, 0x1E4u) || ++n > 4096u)
                return good = false, 0u;
            if (half(ram, at) == number)
                return at;
        }
        return 0u;
    }
    // 0x1A0250 and 0x1A02C0
    bool tower() const
    {
        const U root = word(ram, kGp - 0x57B0u);
        const int32_t place = static_cast<int32_t>(word(ram, root));
        return ((place >= 0x15 && place < 0x1D) || (place >= 0x29 && place < 0x31)) && word(ram, root + 4u) == 0u;
    }
    bool rooms() const
    {
        const int32_t place = static_cast<int32_t>(word(ram, word(ram, kGp - 0x57B0u)));
        return (place >= 0x33 && place < 0x3B) || (place >= 0x47 && place < 0x4F);
    }
    bool texture(U raster, U at)
    {
        if (p3fes_native_frame_cuts::setTextureNow(ram, raster))
            return true;
        return state(1u, raster, at);
    }
};

constexpr Layout kReceiverLayout{0x100u, 0x90u, 0x10u, 8u, 0u, 3u};
struct Receiver : Scene
{
    U camera, raster, mode, sphere, fade, surface;
    float strength, range;

    // The rooms under the character: its own and four beside it. `sp`: the guest's frame, where the list lies.
    U around(U numbers[5], U things[5], bool &good) const
    {
        const U ground = thing(0x400u, good);
        const U control = ground ? word(ram, ground + 0x1E0u) : 0u, grid = inRam(control, 0x40u) ? word(ram, control + 0x3Cu) : 0u;
        if (!inRam(grid, 0x34u))
            return good = false, 0u;
        const U cell = 0x869F60u + (word(ram, grid + 0x30u) << 8u) + (word(ram, grid + 0x2Cu) << 4u);
        if (!inRam(cell - 0xB4u, 0x204u))
            return good = false, 0u;
        U n = 0u;
        static constexpr U offsets[5]{0x4Cu, 0x5Cu, 0x3Cu, 0x14Cu, 0u - 0xB4u};
        for (U i = 0u; i < 5u; ++i)
        {
            numbers[i] = half(ram, cell + offsets[i]);
            U same = 0u;
            while (i != 0u && same < n && numbers[same] != numbers[i])
                ++same;
            if (i != 0u && same < n)
                continue;
            things[n] = thing(numbers[i], good);
            if (!good)
                return 0u;
            n += things[n] != 0u;
        }
        return n;
    }

    bool clumps(U sp, U n)
    {
        SET_GPR_U32(ctx, 18, n);
        for (U i = 0u; i < n; ++i)
        {
            const U slot = sp + 0xA0u + 4u * i, room = word(ram, slot);
            SET_GPR_U64(ctx, 19, i);
            SET_GPR_U32(ctx, 21, slot);
            SET_GPR_U32(ctx, 22, room);
            const U field = word(ram, room + 0x160u);
            if (const U one = word(ram, field + 0x10u); one != 0u)
            {
                if (!call(0x4916D0u, 0x19B0E0u, one, 0x19AB30u, sp + 0xD0u))
                    return false;
                continue;
            }
            for (U k = 0u; k < word(ram, field + 0x14u); ++k)
            {
                SET_GPR_U64(ctx, 17, k);
                if (!call(0x4916D0u, 0x19B11Cu, word(ram, field + 0x18u + 4u * k), 0x19AB30u, sp + 0xD0u))
                    return false;
            }
        }
        return true;
    }

    // False: the guest goes on by itself, or was asked to before anything happened (`left`).
    bool run(bool &left)
    {
        left = true;
        const U scene = first(12u), frameOf = word(ram, camera + 4u);
        U numbers[5]{}, things[5]{}, n = 0u;
        bool good = true;
        if (!inRam(scene, 0x164u) || !inRam(word(ram, scene + 0x160u), 0x118u) || !inRam(frameOf, 0xA4u) || surface % 16u != 0u)
            return false;
        const bool inTower = mode == 1u && (tower() || rooms());
        if (inTower)
            n = around(numbers, things, good);
        else if (mode == 1u)
            things[0] = scene, n = 1u;
        for (U i = 0u; i < n; ++i)
            good = good && inRam(things[i], 0x164u) && inRam(word(ram, things[i] + 0x160u), 0x118u);
        if (!good)
            return false;
        left = false;
        Frame frame(ram, ctx, kReceiverLayout);
        const U sp = frame.sp;
        const auto a0 = ctx->r[4], a1 = ctx->r[5], a2 = ctx->r[6], a3 = ctx->r[7], t0 = ctx->r[8], t1 = ctx->r[9];
        SET_GPR_U32(ctx, 16, kSetState);
        std::memcpy(&ctx->r[17], &a3, 8u);
        std::memcpy(&ctx->r[18], &a2, 8u);
        std::memcpy(&ctx->r[19], &a0, 8u);
        std::memcpy(&ctx->r[20], &t1, 8u);
        SET_GPR_U32(ctx, 21, scene);
        std::memcpy(&ctx->r[22], &t0, 8u);
        std::memcpy(&ctx->r[23], &a1, 8u);
        ctx->f[20] = strength;
        ctx->f[22] = range;
        const bool inverse = FPU_C_OLT_S(strength, 0.0f);
        if (!texture(raster, 0x19ABF8u) || !state(2u, 3u, 0x19AC0Cu) || !state(12u, 1u, 0x19AC20u) || !state(9u, 2u, 0x19AC34u) || !state(10u, 5u, 0x19AC48u))
            return false;
        if (inverse)
            ctx->f[20] = strength = FPU_NEG_S(strength);
        if (!state(11u, inverse ? 5u : 6u, inverse ? 0x19AC74u : 0x19AC90u))
            return false;

        std::memcpy(ram + surface + kLight, ram + frameOf + 0x30u, 12u);
        const float window = real(ram, camera + 0x68u);
        ctx->f[21] = window;
        const U to = surface + kToPicture;
        if (!call(0x4C32A0u, 0x19ACC0u, to, frameOf + 0x10u))
            return false;
        // Into the picture, 0 to 1 (0x4C33D0 and 0x4C35D0, both after what is there)
        const float side = FPU_DIV_S(-0.5f, window), depth = FPU_DIV_S(1.0f, FPU_ADD_S(range, window));
        for (U row = 0u; row < 4u; ++row)
        {
            const U at = to + 16u * row;
            put(ram, at, FPU_MUL_S(real(ram, at), side));
            put(ram, at + 4u, FPU_MUL_S(real(ram, at + 4u), side));
            put(ram, at + 8u, FPU_MUL_S(real(ram, at + 8u), depth));
        }
        put(ram, to + 0x30u, FPU_ADD_S(real(ram, to + 0x30u), 0.5f));
        put(ram, to + 0x34u, FPU_ADD_S(real(ram, to + 0x34u), 0.5f));
        put(ram, to + 0x38u, FPU_ADD_S(real(ram, to + 0x38u), 0.0f));
        put(ram, to + 0xCu, word(ram, to + 0xCu) & 0xFFFDFFFCu);

        put(ram, surface + kFade, fade);
        const float level = FPU_MUL_S(255.0f, strength);
        ram[surface + kStrength] = static_cast<uint8_t>(FPU_C_OLE_S(2147483648.0f, level) ? FPU_CVT_W_S(FPU_SUB_S(level, 2147483648.0f)) : FPU_CVT_W_S(level));
        put(ram, surface + kFull, 0u);
        put(ram, surface + kCount, 0u);
        if (mode == 0u)
        {
            const U field = word(ram, scene + 0x160u), special = word(ram, field + 0x10u);
            if (!call(0x464020u, 0x19ADCCu, special ? special : word(ram, field + 8u), sphere, 0x199D90u, surface))
                return false;
        }
        else if (mode == 1u)
        {
            put(ram, sp + 0xD0u, sphere);
            put(ram, sp + 0xD4u, surface);
            for (U i = 0u; i < 5u; ++i)
            {
                putHalf(ram, sp + 0xC0u + 2u * i, numbers[i]);
                put(ram, sp + 0xA0u + 4u * i, things[i]);
            }
            if (!clumps(sp, n))
                return false;
        }

        const U count = word(ram, surface + kCount);
        put(ram, surface + 0x5464u, (word(ram, surface + kFull) * 600u + count) / 3u);
        if (count != 0u)
        {
            SET_GPR_U32(ctx, 17, kSetState);
            if (!texture(raster, 0x19B19Cu) || !state(14u, 0u, 0x19B1B0u) || !state(6u, 1u, 0x19B1C4u) || !state(8u, 0u, 0x19B1D8u) ||
                !call(0x4F1ED0u, 0x19B1F0u, surface, word(ram, surface + kCount), 0u, 0x19u))
                return false;
            if (GPR_U64(ctx, 2) != 0u && (!call(0x4F2150u, 0x19B204u, 3u) || !call(0x4F1F80u, 0x19B20Cu)))
                return false;
            if (word(ram, kGp - 0x4C1Cu) == 1u && !state(14u, 1u, 0x19B22Cu))
                return false;
            put(ram, surface + kCount, 0u);
        }
        SET_GPR_U32(ctx, 16, kSetState);
        if (!state(11u, 6u, 0x19B24Cu) || !state(10u, 5u, 0x19B260u))
            return false;
        SET_GPR_U32(ctx, 2, 1u);
        frame.leave();
        return true;
    }
};

void receiverHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U camera = getRegU32(ctx, 4), sphere = getRegU32(ctx, 7), surface = getRegU32(ctx, 9);
    bool left = true;
    if (ours(ctx, kReceiver) && goodStack(ctx) && inRam(camera, 0x6Cu) && inRam(sphere, 4u) && inRam(surface, 0x54CCu))
    {
        Receiver receiver{{ram, ctx, runtime}, camera, getRegU32(ctx, 5), getRegU32(ctx, 6), sphere, getRegU32(ctx, 8), surface, ctx->f[12], ctx->f[13]};
        receiver.run(left);
    }
    if (left)
    {
        g_guestReceivers += ctx->pc == kReceiver;
        return g_receiver(ram, ctx, runtime);
    }
    ++g_receivers;
}

// The guest's addresses of the two kinds of characters: those who cast a shadow in full, and enemies
struct Places
{
    U camera, light, ltm, straight, clear, begin, draw, states, blend, test, strips[3], blend2, test2, blend3, test3, cull, fog, end, look;
};
constexpr Places kPeople{0x1E4u, 4u, 0x19C87Cu, 0x19C88Cu, 0x19C8A0u, 0x19C8ACu, 0x19C9B4u, 0x19CA38u, 0x19CA98u, 0x19CAACu, {0x19CAF8u, 0x19CB64u, 0x19CBA8u}, 0x19CB08u,
                         0x19CB1Cu, 0x19CBB8u, 0x19CBCCu, 0x19CBE0u, 0x19CC00u, 0x19CC0Cu, 0x19C5A8u};
constexpr Places kEnemies{0x1F0u, 5u, 0x19CF18u, 0x19CF28u, 0x19CF3Cu, 0x19CF48u, 0x19CFB0u, 0x19D01Cu, 0x19D07Cu, 0x19D090u, {0x19D0DCu, 0x19D144u, 0u}, 0x19D0ECu,
                          0x19D100u, 0x19D154u, 0x19D168u, 0x19D17Cu, 0x19D19Cu, 0x19D1A8u, 0x19CC44u};
constexpr Layout kMapLayout{0x140u, 0x90u, 0x10u, 8u, 0u, 2u};

struct Map : Scene
{
    U sp;

    // 0x4C89A0: the scale of the depths
    void depths(U camera)
    {
        float front = real(ram, camera + 0x80u), rear = real(ram, camera + 0x84u);
        if (word(ram, camera + 0x14u) != 2u)
        {
            rear = FPU_DIV_S(1.0f, rear);
            front = FPU_DIV_S(1.0f, front);
        }
        const float low = real(ram, kNear), high = real(ram, kNear + 4u), room = FPU_MUL_S(9.999999747378752e-05f, FPU_SUB_S(high, low));
        const float top = FPU_SUB_S(high, room), bottom = FPU_ADD_S(low, room);
        const float scale = FPU_DIV_S(FPU_SUB_S(top, bottom), FPU_SUB_S(rear, front));
        put(ram, camera + 0x8Cu, scale);
        put(ram, camera + 0x90u, FPU_MUL_S(0.5f, FPU_SUB_S(FPU_ADD_S(0.0f, FPU_ADD_S(top, bottom)), FPU_MUL_S(scale, FPU_ADD_S(rear, front)))));
    }

    bool drawStrip(U at, U camera, float y0, float y1, U colours)
    {
        const float z = real(ram, kNear);
        if (strip(ram, 0.0f, y0, 128.0f, y1, z, colours, colours + 4u))
            return true;
        ctx->f[12] = 0.0f;
        ctx->f[13] = y0;
        ctx->f[14] = 128.0f;
        ctx->f[15] = y1;
        ctx->f[16] = z;
        ctx->f[17] = FPU_DIV_S(1.0f, real(ram, camera + 0x80u));
        return call(kStrip, at, colours, colours + 4u);
    }

    void showParts(U model, bool show)
    {
        for (U i = 0u; i < 5u; ++i)
            ram[model + 0x3B4u + 12u * i] = show ? ram[model + 0x3B4u + 12u * i] | 1u : ram[model + 0x3B4u + 12u * i] & 0xFEu;
    }

    // One character. 1 done, 0 the guest goes on by itself, -1 something unusual, nothing was changed.
    int one(U unit, bool people)
    {
        const Places &at = people ? kPeople : kEnemies;
        if ((word(ram, unit + 0x28u) & 2u) == 0u)
            return 1;
        const U holder = word(ram, unit + at.camera), info = inRam(holder, 0x40u) ? word(ram, holder + 0x3Cu) : 0u, model = word(ram, unit + 0x128u);
        if (!inRam(info, 0x48u))
            return -1;
        if (half(ram, info + 0xAu) != 1u)
            return 1;
        const U camera = word(ram, info + 0x44u);
        const float radius = real(ram, info + 0x18u);
        if (static_cast<int32_t>(word(ram, info)) <= 0)
            return 1;
        const U light = (word(ram, unit + 0x28u) & 0x80000000u) != 0u ? unit + 0x30u : first(at.light); // +0x120 a matrix
        const U frame = inRam(camera, 0x94u) ? word(ram, camera + 4u) : 0u;
        if (!inRam(model, 0x428u) || !inRam(light, 0x160u) || !canMove(frame))
            return -1;
        SET_GPR_U32(ctx, 17, camera);
        ctx->f[20] = radius;

        // The camera looks along the light, from half its range before the middle of the character. RenderWare's check
        // whether the matrix is orthogonal is left out: it only sets three flags which are cleared right after.
        for (U row = 0u; row < 3u; ++row)
            std::memmove(ram + frame + 0x10u + 16u * row, ram + light + 0x120u + 16u * row, 12u);
        const float reach = FPU_MUL_S(real(ram, kGp - 0x7F40u), radius);
        ctx->f[21] = reach;
        put(ram, camera + 0x84u, FPU_MUL_S(10.0f, reach));
        put(ram, camera + 0x80u, FPU_MUL_S(real(ram, kGp - 0x7DCCu), reach));
        depths(camera);
        const int32_t place = static_cast<int32_t>(word(ram, word(ram, kGp - 0x57B0u)));
        const bool wide = tower() || rooms() || (place >= 0x1E && place < 0x27);
        const float window = FPU_MUL_S(wide ? 2.0f : real(ram, kGp - 0x7BA0u), reach);
        put(ram, camera + 0x68u, window);
        put(ram, camera + 0x6Cu, window);
        const float inverse = FPU_DIV_S(1.0f, window);
        put(ram, camera + 0x70u, inverse);
        put(ram, camera + 0x74u, inverse);
        float middle[3], ahead[3];
        std::memcpy(middle, ram + model + 0x30u, 12u);
        std::memcpy(ahead, ram + frame + 0x30u, 12u);
        middle[1] = FPU_ADD_S(middle[1], FPU_DIV_S(radius, 2.0f));
        const float before = FPU_MUL_S(-0.5f, real(ram, camera + 0x84u));
        for (U axis = 0u; axis < 3u; ++axis)
        {
            const U where = frame + 0x40u + 4u * axis;
            const float now = real(ram, where);
            const float way = FPU_ADD_S(FPU_ADD_S(0.0f, FPU_ADD_S(FPU_NEG_S(now), middle[axis])), FPU_MUL_S(ahead[axis], before));
            put(ram, where, FPU_ADD_S(now, way));
        }
        put(ram, frame + 0x1Cu, word(ram, frame + 0x1Cu) & 0xFFFDFFFCu);
        moved(frame);
        if (!call(0x4CB2F0u, at.ltm, frame))
            return 0;
        const U ltm = getRegU32(ctx, 2);
        if (!call(0x4C2FB0u, at.straight, ltm, ltm) || !call(0x4C9E90u, at.clear, camera, kGp - 0x4BB8u, 3u) || !call(0x4C9D10u, at.begin, camera))
            return 0;
        if (GPR_U64(ctx, 2) == 0u)
            return 1;
        if (!character(unit, people, at.draw))
            return 0;
        return finish(camera, people, at);
    }

    bool character(U unit, bool people, U at)
    {
        U model = word(ram, unit + 0x128u);
        if (people)
        {
            const U plain = word(ram, kGp - 0x6BACu);
            put(ram, sp + 0x13Cu, word(ram, model + 0xD0u));
            put(ram, sp + 0x138u, plain);
            put(ram, model + 0xD0u, plain);
        }
        showParts(model, false);
        put(ram, kGp - 0x4B98u, 1u);
        if (const U kind = half(ram, model + 0xD6u); people && half(ram, model + 0xD4u) == 1u && (kind == 2u || kind == 4u || kind == 5u || kind == 7u || kind == 8u))
            put(ram, kGp - 0x6B04u, 0u);
        putHalf(ram, model + 0xD8u, half(ram, model + 0xD8u) | 4u);
        if (!call(0x317A20u, at, model))
            return false;
        model = word(ram, unit + 0x128u);
        putHalf(ram, model + 0xD8u, half(ram, model + 0xD8u) & 0xFFFBu);
        if (people)
            put(ram, kGp - 0x6B04u, 1u);
        put(ram, kGp - 0x4B98u, 0u);
        showParts(model, true);
        if (people)
            put(ram, model + 0xD0u, word(ram, sp + 0x13Cu));
        return true;
    }

    // The strips that let the shadow fade out towards the feet
    int finish(U camera, bool people, const Places &at)
    {
        constexpr U colours = 0x678960u;
        SET_GPR_U32(ctx, people ? 20 : 19, kSetState);
        if (!state(14u, 0u, at.states) || !state(6u, 0u, at.states + 0x14u) || !state(8u, 0u, at.states + 0x28u) || !state(7u, 2u, at.states + 0x3Cu) ||
            !texture(0u, at.states + 0x50u) || !sky(2u, 0x44u, at.blend) || !sky(3u, 0x717FBu, at.test))
            return 0;
        SET_GPR_U32(ctx, 16, kNear);
        if (!drawStrip(at.strips[0], camera, 0.0f, 48.0f, colours) || !sky(2u, 0x44u, at.blend2) || !sky(3u, 0x3C803u, at.test2) ||
            !drawStrip(at.strips[1], camera, 48.0f, people ? 76.0f : 128.0f, colours + 4u) ||
            (people && !drawStrip(at.strips[2], camera, 76.0f, 128.0f, colours + 8u)) || !sky(2u, 0x44u, at.blend3) || !sky(3u, 0x717FBu, at.test3) ||
            !state(20u, 2u, at.cull) || (word(ram, kGp - 0x4C1Cu) == 1u && !state(14u, 1u, at.fog)) || !call(0x4C9D00u, at.end, camera))
            return 0;
        return 1;
    }
};

void mapHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U task = getRegU32(ctx, 4), work = ours(ctx, kMap) && inRam(task, 0x40u) ? word(ram, task + 0x3Cu) : 0u;
    U lights[3];
    for (U i = 0u; i < 3u; ++i)
        lights[i] = word(ram, kGp - 0x4C48u + 4u * i); // for all, from one side, for characters
    if (!inRam(work, 4u) || word(ram, work) != 1u || !goodStack(ctx) || !inRam(lights[0], 4u) || !inRam(lights[1], 4u) || !inRam(lights[2], 4u) ||
        !inRam(word(ram, kGp - 0x57B0u), 12u) || !inRam(word(ram, word(ram, kGp - 0x57B0u) + 8u), 0x58u))
    {
        g_guestMaps += ctx->pc == kMap;
        return g_map(ram, ctx, runtime);
    }
    ++g_maps;
    Frame frame(ram, ctx, kMapLayout);
    Map map{{ram, ctx, runtime}, frame.sp};
    U unit = map.first(1u);
    const U enemies = map.first(3u);
    SET_GPR_U32(ctx, 18, enemies);
    static constexpr U order[3]{1u, 2u, 0u};
    for (U i = 0u; i < 3u; ++i)
    {
        SET_GPR_U32(ctx, 21 + i, ram[lights[order[i]] + 2u]);
        ram[lights[order[i]] + 2u] = 0u;
    }
    for (const bool people : {true, false})
    {
        for (unit = people ? unit : enemies; unit != 0u; unit = word(ram, unit + 0xF8u))
        {
            SET_GPR_U32(ctx, people ? 19 : 18, unit);
            const int done = inRam(unit, 0x1F4u) ? map.one(unit, people) : -1;
            if (done == 0)
                return;
            if (done < 0)
            {
                ++g_guestMaps;
                return map.goOn(g_map, people ? kPeople.look : kEnemies.look);
            }
        }
    }
    for (U i = 0u; i < 3u; ++i)
        ram[word(ram, kGp - 0x4C48u + 4u * order[i]) + 2u] = static_cast<uint8_t>(getRegU32(ctx, 21 + i));
    SET_GPR_U64(ctx, 2, 0u);
    frame.leave();
}
}

bool install(PS2Runtime &runtime)
{
    if (const char *option = std::getenv("P3FES_NATIVE_SHADOWS"); option && *option == '0')
        return false;
    const auto bind = [&](U address, Fn function, Fn &original) {
        const Fn current = runtime.hasFunction(address) ? runtime.lookupFunction(address) : nullptr;
        if (!current || current == function)
            return current != nullptr;
        original = current;
        return runtime.replaceFunction(address, function);
    };
    const bool triangles = bind(kTriangle, &triangleHook, g_triangle), strips = bind(kStrip, &stripHook, g_strip);
    const bool receivers = bind(kReceiver, &receiverHook, g_receiver);
    return bind(kMap, &mapHook, g_map) && receivers && strips && triangles;
}

void setEnabled(bool enabled) { g_enabled = enabled; }

void logCounters()
{
    std::fprintf(stderr, "[p3fes-native-shadows] pictures=%llu guest=%llu strips=%llu guest=%llu surfaces=%llu guest=%llu triangles=%llu kept=%llu guest=%llu\n", g_maps,
                 g_guestMaps, g_strips, g_guestStrips, g_receivers, g_guestReceivers, g_triangles, g_kept, g_guestTriangles);
}
}
