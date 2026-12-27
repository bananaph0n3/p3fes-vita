#include "p3fes_native_collision.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace p3fes_native_collision
{
namespace
{
using U = uint32_t;
using Fn = PS2Runtime::RecompiledFunction;
constexpr U kLine = 0x461EA0u, kSphere = 0x462BB0u, kEvery = 0x461D00u, kTriangle = 0x4BAE00u, kStep = 0x1ABD20u, kStepAfterClear = 0x1ABE64u;
Fn g_line, g_sphere, g_every, g_step;
unsigned long long g_plain, g_plainTriangles, g_plainTested; // spheres against meshes without a tree
bool g_verify = false;
struct Counts { unsigned long long queries, missed, triangles, wrong; } // triangles: after their boxes
    g_lines, g_spheres;

U word(const uint8_t *ram, U a) { U v; std::memcpy(&v, ram + a, 4u); return v; }
U half(const uint8_t *ram, U a) { uint16_t v; std::memcpy(&v, ram + a, 2u); return v; }
bool inRam(U a, U size) { return a >= 0x1000u && (a & 1u) == 0u && size <= PS2_RAM_SIZE && a <= PS2_RAM_SIZE - size; }

struct V3 { float x, y, z; };
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float size(V3 a) { return std::fabs(a.x) + std::fabs(a.y) + std::fabs(a.z); }
float axis(V3 a, U offset) { return offset == 0u ? a.x : offset == 4u ? a.y : a.z; }
V3 vector(const uint8_t *p) { V3 v; std::memcpy(&v, p, 12u); return v; }
bool ordinary(float v) { return std::fabs(v) < 1e7f; } // false for NaN too

// Geometry: +0x10 triangles, +0x2C their vertex numbers (8 bytes each), +0x5C first morph target, whose +0x14 are the
// vertices. The collision tree hangs at a plugin offset the game keeps at gp-0x45C8: +4 upper and +0x10 lower corner of
// its box, +0x1C triangles, +0x1E splits, +0x20 the splits, +0x24 triangle numbers in the order of the leaves (or none).
// Split: two halves of 8 bytes, the first reaches up to its value, the second starts at its own. +0 axis (0, 4, 8), +1
// triangles of a leaf or 0xFF, +2 number of the first triangle or of the next split, +4 the value.
struct Mesh
{
    const uint8_t *ram, *vertices, *triangles;
    U count, tree, splits, splitCount, map;

    bool read(const uint8_t *memory, const R5900Context *ctx)
    {
        ram = memory;
        const U geometry = getRegU32(ctx, 4), slot = getRegU32(ctx, 28) - 0x45C8u;
        if (!inRam(geometry, 0x60u) || !inRam(slot, 4u) || !inRam(geometry + word(ram, slot), 4u))
            return false;
        const U morph = word(ram, geometry + 0x5Cu), list = word(ram, geometry + 0x2Cu);
        count = word(ram, geometry + 0x10u);
        if (!inRam(morph, 0x18u) || count > 0x10000u || !inRam(list, count * 8u) || !inRam(word(ram, morph + 0x14u), 0x10000u * 12u))
            return false;
        vertices = ram + word(ram, morph + 0x14u);
        triangles = ram + list;
        tree = word(ram, geometry + word(ram, slot));
        if (tree == 0u)
            return true;
        if (!inRam(tree, 0x28u))
            return false;
        splitCount = half(ram, tree + 0x1Eu);
        splits = word(ram, tree + 0x20u);
        map = word(ram, tree + 0x24u);
        return (splitCount == 0u || inRam(splits, splitCount * 16u)) && (map == 0u || inRam(map, 0x20000u));
    }

    void corners(U triangle, V3 &a, V3 &b, V3 &c) const
    {
        uint16_t n[3];
        std::memcpy(n, triangles + triangle * 8u, 6u);
        a = vector(vertices + n[0] * 12u);
        b = vector(vertices + n[1] * 12u);
        c = vector(vertices + n[2] * 12u);
    }
};

// The boxes of a mesh's triangles in the order of its tree, eight by eight, with a box around each eight, and those eight by
// eight again. The guest's tree has four triangles to a leaf, and nodes, triangles and corners lie all over the memory: in the
// train of May 9 the Vita waited for them 3 to 5 ms a frame. These are read from front to back.
struct alignas(16) Eight { float low[3][8], high[3][8]; };
struct Boxes
{
    U vertices = 0u, triangles = 0u, tree = 0u, count = 0u, next = 0u;
    std::vector<Eight> small, large;
    std::vector<uint16_t> number; // the triangle in each place

    static void one(const Mesh &mesh, U triangle, float (&low)[3], float (&high)[3])
    {
        V3 a, b, c;
        mesh.corners(triangle, a, b, c);
        for (U i = 0u; i < 3u; ++i)
        {
            const float x = axis(a, i * 4u), y = axis(b, i * 4u), z = axis(c, i * 4u);
            low[i] = std::min({x, y, z});
            high[i] = std::max({x, y, z});
            const float room = (high[i] - low[i]) * 1e-4f; // what the tests spare
            low[i] -= room;
            high[i] += room;
        }
    }
    static void clear(Eight &e)
    {
        for (U i = 0u; i < 3u; ++i)
            for (U k = 0u; k < 8u; ++k)
            {
                e.low[i][k] = 1e30f;
                e.high[i][k] = -1e30f;
            }
    }
    static void put(Eight &e, U place, const float (&low)[3], const float (&high)[3])
    {
        for (U i = 0u; i < 3u; ++i)
        {
            e.low[i][place] = low[i];
            e.high[i][place] = high[i];
        }
    }
    void make(const Mesh &mesh)
    {
        vertices = static_cast<U>(mesh.vertices - mesh.ram);
        triangles = static_cast<U>(mesh.triangles - mesh.ram);
        tree = mesh.tree;
        count = mesh.count;
        next = 0u;
        const bool ordered = tree != 0u && mesh.map != 0u && half(mesh.ram, tree + 0x1Cu) == count;
        number.resize(count);
        small.resize((count + 7u) / 8u);
        large.resize((small.size() + 7u) / 8u);
        for (Eight &e : large)
            clear(e);
        for (U i = 0u; i < count; ++i)
        {
            U triangle = ordered ? half(mesh.ram, mesh.map + i * 2u) : i;
            if (triangle >= count)
                triangle = i;
            number[i] = static_cast<uint16_t>(triangle);
            float low[3], high[3];
            one(mesh, triangle, low, high);
            if (i % 8u == 0u)
                clear(small[i / 8u]);
            put(small[i / 8u], i % 8u, low, high);
            Eight &l = large[i / 64u];
            for (U k = 0u; k < 3u; ++k)
            {
                l.low[k][i / 8u % 8u] = std::min(l.low[k][i / 8u % 8u], low[k]);
                l.high[k][i / 8u % 8u] = std::max(l.high[k][i / 8u % 8u], high[k]);
            }
        }
        if (ordered) // every triangle once?
        {
            std::vector<bool> seen(count);
            for (const uint16_t t : number)
                seen[t] = true;
            if (std::find(seen.begin(), seen.end(), false) != seen.end())
            {
                Mesh plain = mesh;
                plain.map = 0u;
                make(plain);
            }
        }
    }
    // Still those of the mesh? One triangle is looked at with every query, another each time. (Meshes that go away or are
    // changed the regular way are forgotten at once, see forget().)
    bool current(const Mesh &mesh)
    {
        if (vertices != static_cast<U>(mesh.vertices - mesh.ram) || triangles != static_cast<U>(mesh.triangles - mesh.ram) || tree != mesh.tree || count != mesh.count)
            return false;
        if (count == 0u)
            return true;
        next = next + 1u < count ? next + 1u : 0u;
        float low[3], high[3];
        one(mesh, number[next], low, high);
        const Eight &e = small[next / 8u];
        for (U i = 0u; i < 3u; ++i)
            if (!(e.low[i][next % 8u] == low[i] && e.high[i][next % 8u] == high[i]))
                return false;
        return true;
    }
};
std::unordered_map<U, Boxes> g_boxes; // by geometry
unsigned long long g_made;
const Boxes &boxesOf(U geometry, const Mesh &mesh)
{
    const auto found = g_boxes.find(geometry);
    if (found != g_boxes.end() && found->second.current(mesh))
        return found->second;
    if (found == g_boxes.end() && g_boxes.size() >= 512u)
        g_boxes.clear();
    ++g_made;
    Boxes &boxes = g_boxes[geometry];
    boxes.make(mesh);
    return boxes;
}

// What a query reaches: a box, and for a line also the line itself.
struct Reach
{
    float low[3], high[3];
    bool line = false;
    float from[3]{}, slope[3]{}; // slope 0: not used, the line does not move along this axis
};
// A byte of ones for each of the eight that may be reached
inline uint64_t reached(const Eight &e, const Reach &r)
{
#if defined(__ARM_NEON)
    uint32x4_t in[2];
    for (U h = 0u; h < 2u; ++h)
    {
        uint32x4_t m = vandq_u32(vcleq_f32(vld1q_f32(e.low[0] + h * 4u), vdupq_n_f32(r.high[0])), vcgeq_f32(vld1q_f32(e.high[0] + h * 4u), vdupq_n_f32(r.low[0])));
        m = vandq_u32(m, vandq_u32(vcleq_f32(vld1q_f32(e.low[1] + h * 4u), vdupq_n_f32(r.high[1])), vcgeq_f32(vld1q_f32(e.high[1] + h * 4u), vdupq_n_f32(r.low[1]))));
        in[h] = vandq_u32(m, vandq_u32(vcleq_f32(vld1q_f32(e.low[2] + h * 4u), vdupq_n_f32(r.high[2])), vcgeq_f32(vld1q_f32(e.high[2] + h * 4u), vdupq_n_f32(r.low[2]))));
        if (r.line)
        {
            float32x4_t start = vdupq_n_f32(0.0f), end = vdupq_n_f32(1.0f);
            for (U i = 0u; i < 3u; ++i)
                if (r.slope[i] != 0.0f)
                {
                    const float32x4_t o = vdupq_n_f32(r.from[i]);
                    const float32x4_t a = vmulq_n_f32(vsubq_f32(vld1q_f32(e.low[i] + h * 4u), o), r.slope[i]), b = vmulq_n_f32(vsubq_f32(vld1q_f32(e.high[i] + h * 4u), o), r.slope[i]);
                    start = vmaxq_f32(start, vminq_f32(a, b));
                    end = vminq_f32(end, vmaxq_f32(a, b));
                }
            in[h] = vandq_u32(in[h], vcleq_f32(start, vaddq_f32(end, vdupq_n_f32(0.021f))));
        }
    }
    return vget_lane_u64(vreinterpret_u64_u8(vmovn_u16(vcombine_u16(vmovn_u32(in[0]), vmovn_u32(in[1])))), 0);
#else
    uint64_t mask = 0u;
    for (U k = 0u; k < 8u; ++k)
    {
        bool in = true;
        float start = 0.0f, end = 1.0f;
        for (U i = 0u; i < 3u; ++i)
        {
            in = in && e.low[i][k] <= r.high[i] && e.high[i][k] >= r.low[i];
            if (r.line && r.slope[i] != 0.0f)
            {
                const float a = (e.low[i][k] - r.from[i]) * r.slope[i], b = (e.high[i][k] - r.from[i]) * r.slope[i];
                start = std::max(start, std::min(a, b));
                end = std::min(end, std::max(a, b));
            }
        }
        if (in && !(start > end + 0.021f))
            mask |= uint64_t{0xFF} << (k * 8u);
    }
    return mask;
#endif
}
template <class Touches>
bool anyOf(const Boxes &boxes, const Reach &reach, Touches touches)
{
    for (U l = 0u; l < boxes.large.size(); ++l)
        for (uint64_t many = reached(boxes.large[l], reach); many != 0u;)
        {
            const U m = static_cast<U>(__builtin_ctzll(many)) >> 3u, s = l * 8u + m;
            many &= ~(uint64_t{0xFF} << (m * 8u));
            for (uint64_t few = reached(boxes.small[s], reach); few != 0u;)
            {
                const U k = static_cast<U>(__builtin_ctzll(few)) >> 3u;
                few &= ~(uint64_t{0xFF} << (k * 8u));
                if (touches(boxes.number[s * 8u + k]))
                    return true;
            }
        }
    return false;
}

// Rounding: the guest cuts off, this code may round to nearest. Both stay within a few units in the last place of the
// terms that go into a sum, so every comparison gets that much room.
constexpr float kRound = 4e-6f;

bool lineMayTouch(U geometry, const Mesh &mesh, V3 from, V3 to)
{
    const V3 along = to - from;
    if (!ordinary(from.x) || !ordinary(from.y) || !ordinary(from.z) || !ordinary(to.x) || !ordinary(to.y) || !ordinary(to.z))
        return true;
    const float length = size(along);
    // The guest's own test (Moeller and Trumbore, one side only): the determinant above 1e-8, and all of u, v, u + v and
    // the place on the line between 0 and the determinant, with 1e-5 of it to spare.
    const auto touches = [&](U triangle) {
        ++g_lines.triangles;
        V3 a, b, c;
        mesh.corners(triangle, a, b, c);
        const V3 ab = b - a, ac = c - a, p = cross(along, ac);
        const float weight = length * size(ac) * kRound;
        const float det = dot(ab, p), spare = size(ab) * weight;
        if (det + spare <= 0.0f)
            return false;
        const V3 t = from - a;
        const float room = 2e-5f * std::fabs(det) + spare, far = size(t);
        const float u = dot(t, p), uRoom = room + far * weight;
        if (u < -uRoom || u > det + uRoom)
            return false;
        const V3 q = cross(t, ab);
        const float v = dot(along, q), vRoom = room + far * size(ab) * length * kRound;
        if (v < -vRoom || u + v > det + uRoom + vRoom)
            return false;
        const float place = dot(ac, q), placeRoom = room + far * size(ab) * size(ac) * kRound;
        return !(place < -placeRoom || place > det + placeRoom);
    };
    Reach reach;
    reach.line = true;
    for (U i = 0u; i < 3u; ++i)
    {
        const float a = axis(from, i * 4u), b = axis(to, i * 4u), d = b - a;
        const float room = 4e-5f * std::max(std::fabs(a), std::fabs(b)) + 4e-5f * length + 1e-4f;
        reach.low[i] = std::min(a, b) - room;
        reach.high[i] = std::max(a, b) + room;
        reach.from[i] = a;
        reach.slope[i] = std::fabs(d) > 100.0f * room ? 1.0f / d : 0.0f; // so that the 0.021 at the end of the test covers the room
    }
    return anyOf(boxesOf(geometry, mesh), reach, touches);
}

float squaredDistance(V3 p, V3 a, V3 b, V3 c) // point to triangle
{
    const V3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f)
        return dot(ap, ap);
    const V3 bp = p - b;
    const float d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3)
        return dot(bp, bp);
    const V3 cp = p - c;
    const float d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6)
        return dot(cp, cp);
    const auto to = [&](V3 q) { const V3 d = p - q; return dot(d, d); };
    if (const float vc = d1 * d4 - d3 * d2; vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f && d1 - d3 > 0.0f)
        return to(a + ab * (d1 / (d1 - d3)));
    if (const float vb = d5 * d2 - d1 * d6; vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f && d2 - d6 > 0.0f)
        return to(a + ac * (d2 / (d2 - d6)));
    const float e = d4 - d3, f = d5 - d6;
    if (const float va = d3 * d6 - d5 * d4; va <= 0.0f && e >= 0.0f && f >= 0.0f && e + f > 0.0f)
        return to(b + (c - b) * (e / (e + f)));
    const V3 normal = cross(ab, ac);
    const float area = dot(normal, normal), height = dot(normal, ap);
    return area > 0.0f ? height * height / area : 0.0f;
}

// Can the sphere touch a triangle? The guest's own test has the last word.
struct Ball
{
    V3 centre;
    float reach;
    Reach box;
    bool set(V3 at, float radius)
    {
        if (!ordinary(at.x) || !ordinary(at.y) || !ordinary(at.z) || !ordinary(radius) || !(radius >= 0.0f))
            return false;
        centre = at;
        reach = radius * 1.002f + 2e-5f * size(at) + 1e-5f;
        for (U i = 0u; i < 3u; ++i)
        {
            box.low[i] = axis(at, i * 4u) - reach;
            box.high[i] = axis(at, i * 4u) + reach;
        }
        return true;
    }
    bool may(const Mesh &mesh, U triangle) const
    {
        V3 a, b, c;
        mesh.corners(triangle, a, b, c);
        a = a - centre;
        b = b - centre;
        c = c - centre;
        for (U offset = 0u; offset < 12u; offset += 4u)
        {
            const float x = axis(a, offset), y = axis(b, offset), z = axis(c, offset);
            if (std::min({x, y, z}) > reach || std::max({x, y, z}) < -reach)
                return false;
        }
        const float room = reach + 1e-4f * (size(a) + size(b) + size(c)); // long triangles near a small sphere
        return !(squaredDistance({0.0f, 0.0f, 0.0f}, a, b, c) > room * room);
    }
};
bool sphereMayTouch(U geometry, const Mesh &mesh, V3 centre, float radius)
{
    Ball ball;
    if (!ball.set(centre, radius))
        return true;
    return anyOf(boxesOf(geometry, mesh), ball.box, [&](U triangle) {
        ++g_spheres.triangles;
        return ball.may(mesh, triangle);
    });
}

U g_calls = 0u; // verify: callbacks the guest made
Fn g_callback = nullptr;
void countingCallback(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    ++g_calls;
    g_callback(ram, ctx, runtime);
}

void run(bool may, Counts &counts, U callback, Fn guest, uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    ++counts.queries;
    counts.missed += !may;
    if (may)
        return guest(ram, ctx, runtime);
    if (!g_verify)
    {
        ctx->pc = getRegU32(ctx, 31);
        return;
    }
    const Fn original = runtime->hasFunction(callback) ? runtime->lookupFunction(callback) : nullptr;
    if (original == nullptr)
        return guest(ram, ctx, runtime);
    const U back = getRegU32(ctx, 31), before = g_calls;
    g_callback = original;
    runtime->replaceFunction(callback, &countingCallback);
    guest(ram, ctx, runtime);
    for (U n = 0u; ctx->pc != back && n < 65536u && runtime->hasFunction(ctx->pc); ++n)
        runtime->lookupFunction(ctx->pc)(ram, ctx, runtime);
    runtime->replaceFunction(callback, original);
    if (g_calls != before && ++counts.wrong <= 8u)
        std::fprintf(stderr, "[p3fes-collision] a query called %u times although the check ruled it out\n", g_calls - before);
}

void lineHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U line = getRegU32(ctx, 5);
    Mesh mesh;
    if (ctx->pc != kLine || !inRam(line, 24u) || !mesh.read(ram, ctx))
        return g_line(ram, ctx, runtime);
    run(lineMayTouch(getRegU32(ctx, 4), mesh, vector(ram + line), vector(ram + line + 12u)), g_lines, getRegU32(ctx, 7), g_line, ram, ctx, runtime);
}

void sphereHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U sphere = getRegU32(ctx, 5);
    Mesh mesh;
    if (ctx->pc != kSphere || !inRam(sphere, 16u) || !mesh.read(ram, ctx))
        return g_sphere(ram, ctx, runtime);
    float radius;
    std::memcpy(&radius, ram + sphere + 12u, 4u);
    run(sphereMayTouch(getRegU32(ctx, 4), mesh, vector(ram + sphere), radius), g_spheres, getRegU32(ctx, 7), g_sphere, ram, ctx, runtime);
}

// A sphere against a mesh without a tree (a0 geometry, a1 sphere, a2 and t0 what the callback gets, a3 the callback): the guest tests
// one triangle after the other. The cave of August 6 is such a mesh: 21 ms a frame on the Vita. This goes to the triangles near the
// sphere only, in the same order, with the guest's own test and callback. Registers and stack are as the guest has them at each call,
// so when one has to wait the guest's code goes on by itself behind it.
void everyHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U geometry = getRegU32(ctx, 4), sphere = getRegU32(ctx, 5), top = getRegU32(ctx, 29), sp = top - 0xF0u;
    Mesh mesh;
    Ball ball;
    float at[4];
    if (ctx->pc != kEvery || (top & 15u) != 0u || !inRam(sp, 0xF0u) || !inRam(sphere, 16u) || !mesh.read(ram, ctx) || mesh.tree != 0u || mesh.count < 32u)
        return g_every(ram, ctx, runtime);
    std::memcpy(at, ram + sphere, 16u);
    if (!ball.set({at[0], at[1], at[2]}, at[3]) || at[3] == 0.0f)
        return g_every(ram, ctx, runtime);
    std::vector<uint16_t> near; // the callback may ask again, and the boxes may go
    anyOf(boxesOf(geometry, mesh), ball.box, [&](U triangle) {
        if (ball.may(mesh, triangle))
            near.push_back(static_cast<uint16_t>(triangle));
        return false;
    });
    ++g_plain;
    g_plainTriangles += mesh.count;
    g_plainTested += near.size();

    const auto put = [&](U offset, const auto &value) { std::memcpy(ram + sp + offset, &value, sizeof(value)); };
    static constexpr int kSaved[] = {16, 17, 18, 19, 20, 21, 22, 23, 30};
    for (U i = 0u; i < 9u; ++i)
        put(0x10u + 0x10u * i, GPR_VEC(ctx, kSaved[i]));
    put(0xA0u, GPR_U64(ctx, 31));
    put(0x00u, ctx->f[20]);
    put(0xBCu, getRegU32(ctx, 6));
    put(0xB8u, getRegU32(ctx, 7));
    put(0xB4u, getRegU32(ctx, 8));
    const auto set = [&](int reg, U value) { SET_GPR_S32(ctx, reg, static_cast<int32_t>(value)); };
    const U vertices = static_cast<U>(mesh.vertices - ram), triangles = static_cast<U>(mesh.triangles - ram);
    SET_GPR_U64(ctx, 30, GPR_U64(ctx, 5));
    SET_GPR_U64(ctx, 23, GPR_U64(ctx, 4));
    set(29, sp);
    set(22, sp + 0xCCu);
    set(19, vertices);
    ctx->f[20] = ps2FpuDivide(ctx->fcr31, 1.0f, at[3]);
    const U callback = word(ram, sp + 0xB8u);
    U tested = 0u, answer = 0u;
    for (const uint16_t triangle : near)
    {
        uint16_t n[3];
        std::memcpy(n, ram + triangles + triangle * 8u, 6u);
        const U corner[3] = {vertices + n[0] * 12u, vertices + n[1] * 12u, vertices + n[2] * 12u};
        set(20, triangle);
        set(21, triangles + triangle * 8u);
        set(18, corner[0]);
        set(17, corner[1]);
        set(16, corner[2]);
        SET_GPR_U64(ctx, 4, GPR_U64(ctx, 30));
        for (U i = 0u; i < 3u; ++i)
            set(5 + static_cast<int>(i), corner[i]);
        set(8, sp + 0xC0u);
        set(9, sp + 0xECu);
        set(31, 0x461DD8u);
        if (!runtime->dispatchGuestBranch(ram, ctx, kTriangle, 0x461DD0u, 0x461DD8u, PS2Runtime::GuestBranchKind::DirectCall, "JAL"))
            return;
        tested = triangle;
        answer = 0u;
        if (GPR_U64(ctx, 2) == 0u)
            continue;
        float distance;
        std::memcpy(&distance, ram + sp + 0xECu, 4u);
        ctx->f[12] = FPU_MUL_S(distance, ctx->f[20]);
        put(0xECu, ctx->f[12]);
        std::memcpy(ram + sp + 0xCCu, ram + corner[0], 12u);
        put(0xD8u, U{triangle});
        for (U i = 0u; i < 3u; ++i)
            put(0xDCu + 4u * i, corner[i]);
        set(4, word(ram, sp + 0xBCu));
        set(5, sp + 0xC0u);
        set(6, word(ram, sp + 0xB4u));
        set(31, 0x461E58u);
        if (!runtime->dispatchGuestBranch(ram, ctx, callback, 0x461E50u, 0x461E58u, PS2Runtime::GuestBranchKind::IndirectCall, "JALR"))
            return;
        answer = 1u;
        if (GPR_U64(ctx, 2) == 0u)
            break;
    }
    if (answer == 0u || (GPR_U64(ctx, 2) != 0u && tested + 1u < mesh.count))
        SET_GPR_U64(ctx, 2, 0u); // the guest ends with the test of the last triangle
    for (U i = 0u; i < 9u; ++i)
    {
        __m128i value;
        std::memcpy(&value, ram + sp + 0x10u + 0x10u * i, 16u);
        SET_GPR_VEC(ctx, kSaved[i], value);
    }
    uint64_t back;
    std::memcpy(&back, ram + sp + 0xA0u, 8u);
    SET_GPR_U64(ctx, 31, back);
    std::memcpy(&ctx->f[20], ram + sp, 4u);
    set(29, top);
    ctx->pc = static_cast<U>(back);
}

// One step of somebody who walks against walls, things and other people (a0 the walls, a1 where he stands, a2 the way he wants to go,
// a3 who he is, f12 how wide he is). Everybody takes three steps a frame, and each began with 128 calls of memset for 12 bytes each to
// clear a table of 64 hits: 1 ms a frame in Tartarus on the Vita, twice that among many Shadows. This does the function up to there and
// goes on in the guest's own code behind the loop.
void stepHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U top = getRegU32(ctx, 29), gp = getRegU32(ctx, 28), from = getRegU32(ctx, 5), way = getRegU32(ctx, 6);
    const U sp = top - 0xCC0u, scene = gp - 0x57B0u;
    if (ctx->pc != kStep || (top & 15u) != 0u || !inRam(sp, 0xCC0u) || !inRam(from, 12u) || !inRam(way, 12u) || !inRam(scene, 4u) || !inRam(gp - 0x7DF4u, 4u) ||
        !inRam(word(ram, scene), 12u) || (word(ram, word(ram, scene) + 8u) != 0u && !inRam(word(ram, word(ram, scene) + 8u), 0x58u)))
        return g_step(ram, ctx, runtime);
    const auto put = [&](U offset, const auto &value) { std::memcpy(ram + sp + offset, &value, sizeof(value)); };
    const auto list = [&](U kind) { const U heads = word(ram, word(ram, scene) + 8u); return heads ? word(ram, heads + 4u * kind) : 0u; };
    // what the guest saves
    put(0xA0u, GPR_U64(ctx, 31));
    static constexpr int kSaved[] = {16, 17, 18, 19, 20, 21, 22, 23, 30};
    for (U i = 0u; i < 9u; ++i)
        put(0x10u + 0x10u * i, GPR_VEC(ctx, kSaved[i]));
    for (U i = 0u; i < 3u; ++i)
        put(4u * i, ctx->f[20 + i]);
    SET_GPR_S32(ctx, 29, static_cast<int32_t>(sp));
    SET_GPR_U64(ctx, 21, GPR_U64(ctx, 4));
    SET_GPR_U64(ctx, 16, GPR_U64(ctx, 5));
    SET_GPR_U64(ctx, 20, GPR_U64(ctx, 6));
    SET_GPR_U64(ctx, 30, GPR_U64(ctx, 7));
    SET_GPR_U64(ctx, 23, 0u);
    ctx->f[20] = ctx->f[12];
    SET_GPR_S32(ctx, 17, static_cast<int32_t>(list(10u)));
    SET_GPR_S32(ctx, 19, static_cast<int32_t>(list(3u)));
    // the sphere at the end of the step, twice
    float sphere[4];
    for (U i = 0u; i < 3u; ++i)
    {
        float a, b;
        std::memcpy(&a, ram + from + 4u * i, 4u);
        std::memcpy(&b, ram + way + 4u * i, 4u);
        sphere[i] = FPU_ADD_S(a, b);
    }
    sphere[3] = ctx->f[20];
    put(0xC30u, sphere);
    put(0xC58u, U{3u});
    put(0xC40u, sphere);
    // the 64 hits: two vectors, the distance (as far as can be) and who it was
    std::memset(ram + sp + 0xE0u, 0, 0x600u);
    const U far = word(ram, gp - 0x7DF4u);
    for (U i = 0u; i < 64u; ++i)
        put(0x6E0u + 4u * i, far);
    std::memset(ram + sp + 0xAE0u, 0, 0x100u);
    put(0xBE8u, U{0u});
    put(0xBE4u, U{0u});
    SET_GPR_U64(ctx, 18, 64u);
    SET_GPR_S32(ctx, 5, static_cast<int32_t>(sp + 0xC40u));
    SET_GPR_S32(ctx, 4, static_cast<int32_t>(sp + 0xBF8u));
    SET_GPR_U64(ctx, 3, 7u);
    ctx->pc = kStepAfterClear;
    g_step(ram, ctx, runtime);
}
}

bool install(PS2Runtime &runtime)
{
    const char *option = std::getenv("P3FES_NATIVE_COLLISION");
    if (option && *option == '0')
        return false;
    g_verify = option && *option == 'v';
    const auto bind = [&](U address, Fn hook, Fn &original) {
        const Fn current = runtime.hasFunction(address) ? runtime.lookupFunction(address) : nullptr;
        if (!current || current == hook)
            return current != nullptr;
        original = current;
        return runtime.replaceFunction(address, hook);
    };
    const bool line = bind(kLine, &lineHook, g_line);
    const bool step = bind(kStep, &stepHook, g_step);
    const bool every = g_verify || bind(kEvery, &everyHook, g_every);
    return bind(kSphere, &sphereHook, g_sphere) && line && step && every;
}

void forget(uint32_t geometry)
{
    if (!g_boxes.empty())
        g_boxes.erase(geometry);
}

void logCounters()
{
    const auto log = [](const char *name, const Counts &c) {
        std::fprintf(stderr, "[p3fes-collision] %s: %llu queries, %llu touch nothing, %llu triangles looked at, wrong %llu\n", name, c.queries,
                     c.missed, c.triangles, c.wrong);
    };
    log("lines", g_lines);
    log("spheres", g_spheres);
    std::fprintf(stderr, "[p3fes-collision] spheres without a tree: %llu queries, %llu triangles, %llu of them tested\n", g_plain, g_plainTriangles, g_plainTested);
    std::fprintf(stderr, "[p3fes-collision] boxes of %u meshes, made %llu times\n", static_cast<unsigned>(g_boxes.size()), g_made);
}
}
