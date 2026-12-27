#include "p3fes_native_shapes.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace p3fes_native_shapes
{
namespace
{
using U = uint32_t;
using Fn = PS2Runtime::RecompiledFunction;
constexpr U kCut = 0x4B0FA0u, kCreate = 0x493710u, kCreateReturn = 0x4AF298u, kLoad = 0x4B4CC0u, kOut = 0x95ED9Cu;
Fn g_cut, g_create, g_load;
bool g_enabled = true;
unsigned long long g_cuts = 0u, g_points = 0u, g_guestCuts = 0u;

U word(const uint8_t *ram, U a) { U v; std::memcpy(&v, ram + a, 4u); return v; }
void put(uint8_t *ram, U a, U v) { std::memcpy(ram + a, &v, 4u); }
bool inRam(U a, U size) { return a >= 0x1000u && a % 4u == 0u && size <= PS2_RAM_SIZE && a <= PS2_RAM_SIZE - size; }

struct Point { float x, y; };
struct Node { int next; U point; };
struct Shape { int head; U count; };

// The outline is a ring of corners. Order of every sum and product as in the game: the picture depends on the last digit only
// here and there, but the triangles have to be the same.
struct Cutter
{
    std::vector<Point> points;
    std::vector<Node> nodes;
    std::vector<U> out;

    const Point &at(int node) const { return points[nodes[static_cast<size_t>(node)].point]; }
    int next(int node) const { return nodes[static_cast<size_t>(node)].next; }

    // RwV2dNormalize 0x4C6B20
    static Point unit(Point v)
    {
        uint32_t state = 0u;
        const float length = ps2FpuSqrt(state, FPU_ADD_S(FPU_MUL_S(v.y, v.y), FPU_MUL_S(v.x, v.x)));
        const float scale = length <= 0.0f ? length : ps2FpuDivide(state, 1.0f, length);
        return {FPU_MUL_S(v.x, scale), FPU_MUL_S(v.y, scale)};
    }
    Point normal(int from, int to) const { return unit({FPU_SUB_S(at(to).y, at(from).y), FPU_SUB_S(at(from).x, at(to).x)}); }
    float distance(int from, int point, Point n) const
    {
        const float y = FPU_SUB_S(at(from).y, at(point).y), x = FPU_SUB_S(at(from).x, at(point).x);
        return FPU_ADD_S(FPU_MUL_S(y, n.y), FPU_MUL_S(x, n.x));
    }
    static U side(float d) { return !(d <= 0.0f) ? 1u : d < 0.0f ? 2u : 4u; } // inside, outside, on the line

    int add(U point, int after)
    {
        const int node = static_cast<int>(nodes.size());
        nodes.push_back({after < 0 ? node : nodes[static_cast<size_t>(after)].next, point});
        if (after >= 0)
            nodes[static_cast<size_t>(after)].next = node;
        return node;
    }
    // Cuts from corner a to corner b (0x4B08C0): the ring keeps the corners before a and from b on, the other part is the answer.
    Shape split(Shape &shape, int a, int b)
    {
        int s = shape.head;
        while (s != a)
            s = next(s);
        const auto collect = [&](int until, U &count) {
            int last = -1;
            count = 0u;
            while (s != until)
            {
                const int following = next(s);
                if (last < 0)
                    nodes[static_cast<size_t>(s)].next = s;
                else
                {
                    nodes[static_cast<size_t>(s)].next = nodes[static_cast<size_t>(last)].next;
                    nodes[static_cast<size_t>(last)].next = s;
                }
                last = s;
                s = following;
                ++count;
            }
            return last;
        };
        U first = 0u, second = 0u;
        const int lastFirst = collect(b, first);
        const int headFirst = add(nodes[static_cast<size_t>(b)].point, lastFirst);
        const int lastSecond = collect(a, second);
        const int headSecond = add(nodes[static_cast<size_t>(a)].point, lastSecond);
        shape = {headFirst, first + 1u};
        return {headSecond, second + 1u};
    }
    // 0x4B0B10. False: a shape that would lead the game astray.
    bool cut(Shape shape, unsigned depth)
    {
        if (depth > 2000u)
            return false;
        if (shape.count == 3u)
        {
            int node = shape.head;
            for (int i = 0; i < 3; ++i, node = next(node))
                out.push_back(nodes[static_cast<size_t>(node)].point);
            return true;
        }
        // a corner where the outline turns the right way
        int before = shape.head, corner = next(before), after = next(corner), ear = -1;
        do
        {
            if (side(distance(before, after, normal(before, corner))) == 1u)
            {
                shape.head = before;
                ear = corner;
                break;
            }
            before = corner;
            corner = after;
            after = next(after);
        } while (before != shape.head);
        if (ear < 0)
            return true;
        // the corner of the rest that lies deepest in the triangle there
        const int a = shape.head, b = next(a), c = next(b);
        int deepest = -1;
        float most = 0.0f;
        if (next(c) != a)
        {
            const Point ab = normal(a, b), bc = normal(b, c), ca = normal(c, a);
            const Point inwards = unit({FPU_SUB_S(at(a).y, at(c).y), FPU_SUB_S(at(c).x, at(a).x)});
            for (int p = next(c); p != a; p = next(p))
            {
                const U all = side(distance(a, p, ab)) & side(distance(b, p, bc)) & side(distance(c, p, ca));
                if (all != 1u)
                    continue;
                const float d = distance(c, p, inwards);
                if (d <= most)
                    continue;
                most = d;
                deepest = p;
            }
        }
        const Shape other = deepest >= 0 ? split(shape, ear, deepest) : split(shape, shape.head, next(next(shape.head)));
        return cut(other, depth + 1u) && cut(shape, depth + 1u);
    }
};

// (list of points, where the number of triangles goes, indices)
bool cutShape(uint8_t *ram, U list, U countAt, U indices)
{
    if (!inRam(list, 8u) || !inRam(countAt, 4u))
        return false;
    U data = word(ram, list), count = word(ram, list + 4u);
    if (count == 0xFFFFFFFFu) // a RwSList
    {
        if (!inRam(data, 8u))
            return false;
        count = word(ram, data + 4u);
        data = word(ram, data);
    }
    --count; // the last point is the first one again
    if (count < 3u || count > 4096u || !inRam(data, count * 0x18u) || !inRam(indices, count * 12u))
        return false;
    static Cutter cutter;
    cutter.points.resize(count);
    uint64_t key = count;
    for (U i = 0u; i < count; ++i)
    {
        uint64_t bits;
        std::memcpy(&bits, ram + data + i * 0x18u + 4u, 8u);
        std::memcpy(&cutter.points[i], &bits, 8u);
        key = (key ^ bits) * 0x9E3779B97F4A7C15ull;
        key ^= key >> 29u;
    }
    // The same few files come again and again: the outlines of before are known.
    struct Known { std::vector<Point> points; std::vector<U> out; };
    static std::unordered_map<uint64_t, Known> known;
    const auto before = known.find(key);
    const bool same = before != known.end() && before->second.points.size() == count && std::memcmp(before->second.points.data(), cutter.points.data(), count * 8u) == 0;
    if (!same)
    {
        cutter.nodes.clear();
        cutter.out.clear();
        int last = -1;
        for (U i = 0u; i < count; ++i)
            last = cutter.add(i, last);
        if (!cutter.cut({last, count}, 0u) || cutter.out.size() > count * 3u)
            return false;
        if (known.size() >= 400u)
            known.clear();
        known[key] = {cutter.points, cutter.out};
    }
    const std::vector<U> &out = same ? before->second.out : cutter.out;
    if (!out.empty())
        std::memcpy(ram + indices, out.data(), out.size() * 4u);
    put(ram, kOut, static_cast<U>(out.size()));
    put(ram, kOut + 4u, indices);
    put(ram, countAt, static_cast<U>(out.size() / 3u));
    g_points += count;
    return true;
}

void cutHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U list = getRegU32(ctx, 4);
    if (ctx->pc != kCut || !g_enabled || !cutShape(ram, list, getRegU32(ctx, 5), getRegU32(ctx, 6)))
    {
        g_guestCuts += ctx->pc == kCut;
        return g_cut(ram, ctx, runtime);
    }
    ++g_cuts;
    SET_GPR_U32(ctx, 2, list);
    ctx->pc = getRegU32(ctx, 31);
}

// RpGeometryCreate (corners, triangles, format) for one of these shapes. Not by "while the file is loaded": the load may have to
// wait and is then taken up again without this module.
void createHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (ctx->pc == kCreate && g_enabled && getRegU32(ctx, 31) == kCreateReturn)
        SET_GPR_U32(ctx, 6, getRegU32(ctx, 6) & ~1u); // rpGEOMETRYTRISTRIP
    g_create(ram, ctx, runtime);
}

void loadHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (ctx->pc != kLoad)
        return g_load(ram, ctx, runtime);
    const U back = getRegU32(ctx, 31);
    const auto begin = std::chrono::steady_clock::now();
    const unsigned long long cuts = g_cuts, points = g_points, guest = g_guestCuts;
    g_load(ram, ctx, runtime);
    static unsigned lines = 0u;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
    if (lines < 40u && ++lines != 0u)
        std::fprintf(stderr, "[p3fes-shapes] 2-D animation loaded in %.1f ms: %llu shapes, %llu points, %llu shapes cut by the game%s\n", ms,
                     g_cuts - cuts, g_points - points, g_guestCuts - guest, ctx->pc == back ? "" : ", not done yet");
}
}

bool install(PS2Runtime &runtime)
{
    if (const char *option = std::getenv("P3FES_NATIVE_SHAPES"); option && *option == '0')
        return false;
    const auto bind = [&](U address, Fn hook, Fn &original) {
        const Fn current = runtime.hasFunction(address) ? runtime.lookupFunction(address) : nullptr;
        if (!current || current == hook)
            return current != nullptr;
        original = current;
        return runtime.replaceFunction(address, hook);
    };
    const bool cut = bind(kCut, &cutHook, g_cut), create = bind(kCreate, &createHook, g_create);
    return bind(kLoad, &loadHook, g_load) && cut && create;
}

void setEnabled(bool enabled) { g_enabled = enabled; }
}
