#include "p3fes_native_outlines.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace p3fes_native_outlines
{
namespace
{
using U = uint32_t;
using Fn = PS2Runtime::RecompiledFunction;
constexpr U kCurve = 0x4ABA20u, kTolerance = 0x95EF60u, kNewEntries = 0x4C1F70u, kPoint = 24u; // a point: kind, x, y, normal x, y, distance along the outline
Fn g_curve;
struct Grows { bool on = false; U sp = 0u, list = 0u, count = 0u; uint64_t args[3] = {}, back = 0u; } g_grows; // the list is being made longer
unsigned long long g_curves = 0u, g_points = 0u, g_again = 0u, g_guest = 0u;

U word(const uint8_t *ram, U a) { U v; std::memcpy(&v, ram + a, 4u); return v; }
void put(uint8_t *ram, U a, U v) { std::memcpy(ram + a, &v, 4u); }
bool inRam(U a, U size) { return a >= 0x1000u && a % 4u == 0u && size <= PS2_RAM_SIZE && a <= PS2_RAM_SIZE - size; }

struct Point { float x, y; };
struct Curve { Point p[4]; };

float half(float a, float b) { return FPU_MUL_S(0.5f, FPU_ADD_S(a, b)); }
Point half(Point a, Point b) { return {half(a.x, b.x), half(a.y, b.y)}; }

// Does a corner lie close enough to the line from the first to the last one? Order of the sums as in the game.
bool close(const Curve &c, int corner, float dx, float dy, float length, float tolerance)
{
    const float y = FPU_SUB_S(c.p[corner].y, c.p[0].y), x = FPU_SUB_S(c.p[corner].x, c.p[0].x);
    const float along = FPU_ADD_S(FPU_MUL_S(y, dy), FPU_MUL_S(x, dx));
    const float size = FPU_SUB_S(FPU_ADD_S(FPU_MUL_S(y, y), FPU_MUL_S(x, x)), tolerance);
    return FPU_C_OLT_S(FPU_MUL_S(length, size), FPU_MUL_S(along, along));
}

void flatten(const Curve &c, int32_t depth, float tolerance, std::vector<Point> &out)
{
    if (--depth >= 0)
    {
        const float dy = FPU_SUB_S(c.p[3].y, c.p[0].y), dx = FPU_SUB_S(c.p[3].x, c.p[0].x);
        const float length = FPU_ADD_S(FPU_MUL_S(dy, dy), FPU_MUL_S(dx, dx));
        if (!close(c, 1, dx, dy, length, tolerance) || !close(c, 2, dx, dy, length, tolerance))
        {
            // 0x4AB910
            const Point middle = {FPU_MUL_S(FPU_ADD_S(c.p[1].x, c.p[2].x), 0.5f), FPU_MUL_S(FPU_ADD_S(c.p[1].y, c.p[2].y), 0.5f)};
            Curve first, second;
            first.p[0] = c.p[0];
            first.p[1] = half(c.p[0], c.p[1]);
            first.p[2] = half(first.p[1], middle);
            second.p[3] = c.p[3];
            second.p[2] = half(c.p[3], c.p[2]);
            second.p[1] = half(second.p[2], middle);
            first.p[3] = second.p[0] = half(first.p[2], second.p[1]);
            flatten(first, depth, tolerance, out);
            flatten(second, depth, tolerance, out);
            return;
        }
    }
    out.push_back(c.p[3]);
}

struct Entry { U kind; float x, y, nx, ny, distance; };

// A face that stands still has the same curves in every picture: the points of the last ones are kept, 1.3 MB at most.
struct Input { Curve curve; Entry last; float tolerance; int32_t depth; U first; }; // all that the points depend on
struct Kept
{
    struct Slot { Input input; U at = 0u, count = 0u; };
    static constexpr U kSlots = 4096u, kEntries = 40000u;
    std::vector<Slot> slots;
    std::vector<Entry> entries;

    static U place(const Input &input)
    {
        U words[sizeof(Input) / 4u], hash = 0u;
        std::memcpy(words, &input, sizeof(words));
        for (const U w : words)
            hash = ((hash << 5u | hash >> 27u) ^ w) * 0x9E3779B1u;
        return hash >> 20u;
    }
    const Entry *find(const Input &input, U at, U &count) const
    {
        if (slots.empty() || slots[at].count == 0u || std::memcmp(&slots[at].input, &input, sizeof(input)) != 0)
            return nullptr;
        count = slots[at].count;
        return entries.data() + slots[at].at;
    }
    void keep(const Input &input, U at, const Entry *from, U count)
    {
        if (count > kEntries)
            return;
        if (slots.empty() || entries.size() + count > kEntries)
        {
            slots.assign(kSlots, {});
            entries.clear();
            entries.reserve(kEntries);
        }
        slots[at] = {input, static_cast<U>(entries.size()), count};
        entries.insert(entries.end(), from, from + count);
    }
} g_kept;

void curveHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (ctx->pc == kCurve && g_grows.on && getRegU32(ctx, 29) == g_grows.sp && getRegU32(ctx, 31) == kCurve)
    {
        // The list has room now: 0x4C1F70 counted the new places as used
        g_grows.on = false;
        put(ram, g_grows.list + 4u, g_grows.count);
        SET_GPR_U64(ctx, 4, g_grows.args[0]);
        SET_GPR_U64(ctx, 5, g_grows.args[1]);
        SET_GPR_U64(ctx, 6, g_grows.args[2]);
        SET_GPR_U64(ctx, 31, g_grows.back);
        if (getRegU32(ctx, 2) == 0u) // no memory: what the game makes of it
            return g_curve(ram, ctx, runtime);
    }
    const U path = getRegU32(ctx, 4), corners = getRegU32(ctx, 5);
    const int32_t depth = static_cast<int32_t>(getRegU32(ctx, 6));
    const U list = inRam(path, 4u) ? word(ram, path) : 0u;
    if (ctx->pc != kCurve || depth > 10 || !inRam(corners, 32u) || !inRam(list, 16u))
        return g_curve(ram, ctx, runtime);
    // RwSList: entries, how many, room for, size of one
    const U entries = word(ram, list), count = word(ram, list + 4u), room = word(ram, list + 8u);
    if (word(ram, list + 12u) != kPoint || count == 0u || count > 0x10000u || room > 0x10000u || !inRam(entries, room * kPoint) || count > room)
        return g_curve(ram, ctx, runtime);
    static_assert(sizeof(Entry) == kPoint && sizeof(Input) == 68u); // no gaps
    Input input;
    std::memcpy(&input.curve, ram + corners, 32u);
    std::memcpy(&input.last, ram + entries + (count - 1u) * kPoint, kPoint);
    std::memcpy(&input.tolerance, ram + kTolerance, 4u);
    input.depth = depth;
    input.first = count < 2u ? 1u : 0u;
    const U place = Kept::place(input);
    U more = 0u;
    const Entry *kept = g_kept.find(input, place, more);
    static std::vector<Point> points;
    if (!kept)
    {
        points.clear();
        flatten(input.curve, depth, input.tolerance, points);
        more = static_cast<U>(points.size());
    }
    else
        --more;
    if (count + more >= room)
    {
        // Room for all points at once, instead of a quarter more again and again. The call returns to this function, also when it has to
        // wait: everything it needs again is kept here.
        ++g_guest;
        g_grows = {true, getRegU32(ctx, 29), list, count, {GPR_U64(ctx, 4), GPR_U64(ctx, 5), GPR_U64(ctx, 6)}, GPR_U64(ctx, 31)};
        SET_GPR_U32(ctx, 4, list);
        SET_GPR_U32(ctx, 5, more + 1u);
        SET_GPR_U32(ctx, 6, 0x30190u); // whose memory
        SET_GPR_U32(ctx, 31, kCurve);
        if (runtime->dispatchGuestBranch(ram, ctx, kNewEntries, kCurve, kCurve, PS2Runtime::GuestBranchKind::DirectCall, "JAL"))
            curveHook(ram, ctx, runtime);
        return;
    }
    ++g_curves;
    g_points += more;
    U n = count + more;
    if (kept)
    {
        ++g_again;
        std::memcpy(ram + entries + (count - 1u) * kPoint, kept, (more + 1u) * kPoint);
        put(ram, list + 4u, n);
        SET_GPR_S32(ctx, 2, static_cast<int32_t>(entries + (n - 1u) * kPoint));
        ctx->pc = getRegU32(ctx, 31);
        return;
    }
    uint32_t state = 0u;
    Entry last = input.last;
    n = count;
    for (const Point &p : points)
    {
        const float dy = FPU_SUB_S(p.y, last.y), dx = FPU_SUB_S(last.x, p.x);
        const float length = ps2FpuSqrt(state, FPU_ADD_S(FPU_MUL_S(dx, dx), FPU_MUL_S(dy, dy)));
        const float scale = FPU_C_OLE_S(length, 0.0f) ? length : ps2FpuDivide(state, 1.0f, length);
        const Entry now = {1u, p.x, p.y, FPU_MUL_S(dy, scale), FPU_MUL_S(dx, scale), FPU_ADD_S(last.distance, length)};
        if (n < 2u)
        {
            last.nx = now.nx;
            last.ny = now.ny;
        }
        else // between the two lines
        {
            const float x = FPU_ADD_S(last.nx, now.nx), y = FPU_ADD_S(last.ny, now.ny);
            const float to = ps2FpuDivide(state, 1.0f, FPU_ADD_S(FPU_MUL_S(last.ny, y), FPU_MUL_S(last.nx, x)));
            last.nx = FPU_MUL_S(x, to);
            last.ny = FPU_MUL_S(y, to);
        }
        std::memcpy(ram + entries + (n - 1u) * kPoint, &last, kPoint);
        last = now;
        ++n;
    }
    std::memcpy(ram + entries + (n - 1u) * kPoint, &last, kPoint);
    static std::vector<Entry> now;
    now.resize(more + 1u);
    std::memcpy(now.data(), ram + entries + (count - 1u) * kPoint, (more + 1u) * kPoint);
    g_kept.keep(input, place, now.data(), more + 1u);
    put(ram, list + 4u, n);
    SET_GPR_S32(ctx, 2, static_cast<int32_t>(entries + (n - 1u) * kPoint));
    ctx->pc = getRegU32(ctx, 31);
}
}

bool install(PS2Runtime &runtime)
{
    if (const char *option = std::getenv("P3FES_NATIVE_OUTLINES"); option && *option == '0')
        return false;
    const Fn current = runtime.hasFunction(kCurve) ? runtime.lookupFunction(kCurve) : nullptr;
    if (!current || current == &curveHook)
        return current != nullptr;
    g_curve = current;
    return runtime.replaceFunction(kCurve, &curveHook);
}

void logCounters()
{
    std::fprintf(stderr, "[p3fes-outlines] curves=%llu points=%llu, same as before=%llu, lists made longer=%llu\n", g_curves, g_points, g_again, g_guest);
}
}
