#include "p3fes_native_model_matrices.h"
#include "p3fes_pose_epoch.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "p3fes_rw_matrix_math.h"
#include "p3fes_quick_rows.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

namespace p3fes_native_model_matrices
{
namespace
{
using U = uint32_t;
constexpr U entry = 0x311730, head = 0x96012c, limit = 256;
PS2Runtime::RecompiledFunction original{};
constexpr U hierarchyEntry = 0x466ef0;
PS2Runtime::RecompiledFunction hierarchyOriginal{};
Counters stats;
bool verifying, diagnostics, disabled, quickOff;
// P3FES_QUICK_BONES=0: every bone on its own, with its own checks
bool quickBones()
{
    static const bool on = [] { const char *v = std::getenv("P3FES_QUICK_BONES"); return !v || *v != '0'; }();
    return on && !quickOff;
}
U rejected[8], logged, firstCallback, loggedWords;

template <class T = U> T readAt(const uint8_t *p)
{
    T v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}
template <class T> void put(uint8_t *p, T v)
{
    std::memcpy(p, &v, sizeof(v));
}

struct alignas(16) Matrix
{
    uint8_t bytes[64];
};
Matrix identity(Matrix m)
{
    U flags = readAt(m.bytes + 12) | 0x20003;
    for (U i = 0; i < 4; ++i)
        for (U j = 0; j < 3; ++j)
            put(m.bytes + i * 16 + j * 4, i == j ? 1.f : 0.f);
    put(m.bytes + 12, flags);
    return m;
}

// Mirror the individual EE operations at 311A68. Do not fuse the diagonal subtraction.
// Both 464760 and 4F7470 store the same 13 words. With q components
// zero or in [2^-24,2] in magnitude, products are multiples of 2^-94.
// Neither denormals nor overflow can occur in the rotation expressions.
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
void apply(Matrix &m, const uint8_t *key)
{
#if defined(__clang__)
#pragma clang fp contract(off)
#endif
    float f[13];
    float x = readAt<float>(key + 8), y = readAt<float>(key + 12);
    float z = readAt<float>(key + 16), w = readAt<float>(key + 20);
    bool plain = true;
    for (U j = 8; j <= 20; j += 4)
    {
        U u = readAt(key + j) & 0x7fffffff;
        plain &= (u == 0) | (u - 0x33800000u <= 0x40000000u - 0x33800000u);
    }
    if (plain)
    {
        const float xx = x * x, yy = y * y, zz = z * z, xy = x * y, yz = y * z, zx = z * x, wx = w * x,
                    wy = w * y, wz = w * z;
        auto p = m.bytes;
        put(p, 1.f - 2.f * (yy + zz));
        put(p + 4, 2.f * (xy + wz));
        put(p + 8, 2.f * (zx - wy));
        put(p + 12, 3u);
        put(p + 16, 2.f * (xy - wz));
        put(p + 20, 1.f - 2.f * (xx + zz));
        put(p + 24, 2.f * (yz + wx));
        put(p + 32, 2.f * (zx + wy));
        put(p + 36, 2.f * (yz - wx));
        put(p + 40, 1.f - 2.f * (xx + yy));
        std::memcpy(p + 48, key + 24, 12);
        return;
    }
    f[12] = FPU_MUL_S(x, x);
    f[11] = FPU_MUL_S(y, y);
    f[10] = FPU_MUL_S(z, z);
    f[9] = FPU_MUL_S(y, z);
    f[8] = FPU_MUL_S(z, x);
    f[7] = FPU_MUL_S(x, y);
    f[6] = FPU_MUL_S(w, x);
    f[5] = FPU_MUL_S(w, y);
    f[4] = FPU_MUL_S(w, z);
    f[3] = 2;
    f[2] = 1;
    f[1] = 0;
    const float acc = FPU_ADD_S(0.f, 1.f);
    auto diag = [&](float a, float b) { return FPU_SUB_S(acc, FPU_MUL_S(2.f, FPU_ADD_S(a, b))); };
    auto plus = [](float a, float b) { return FPU_MUL_S(2.f, FPU_ADD_S(a, b)); };
    auto minus = [](float a, float b) { return FPU_MUL_S(2.f, FPU_SUB_S(a, b)); };
    auto p = m.bytes;
    put(p, diag(f[11], f[10]));
    put(p + 4, plus(f[7], f[4]));
    put(p + 8, minus(f[8], f[5]));
    put(p + 12, 3u);
    put(p + 16, minus(f[7], f[4]));
    put(p + 20, diag(f[12], f[10]));
    put(p + 24, plus(f[9], f[6]));
    put(p + 32, plus(f[8], f[5]));
    put(p + 36, minus(f[9], f[6]));
    put(p + 40, diag(f[12], f[11]));
    std::memcpy(p + 48, key + 24, 12);
}

// 4C2F30 uses clamped VU arithmetic, preserves destination W lanes and reads VF0.w.
Matrix product(const Matrix &a, const Matrix &b, R5900Context &c)
{
    __m128 v[9];
    v[0] = c.vu0_vf[0];
    std::memcpy(v + 5, b.bytes, 64);
    const auto mask = _mm_castsi128_ps(_mm_set_epi32(0, -1, -1, -1));
    Matrix out;
    for (int i = 0; i < 4; ++i)
    {
        const auto p = a.bytes + 16 * i;
        auto acc = PS2_VMUL(v[5], _mm_set1_ps(readAt<float>(p)));
        acc = PS2_VADD(acc, PS2_VMUL(v[6], _mm_set1_ps(readAt<float>(p + 4))));
        acc = PS2_VADD(acc, PS2_VMUL(v[7], _mm_set1_ps(readAt<float>(p + 8))));
        if (i == 3)
        {

            acc = PS2_VADD(acc, PS2_VMUL(v[8], _mm_shuffle_ps(v[0], v[0], 255)));
        }
        auto row = _mm_blendv_ps(c.vu0_vf[9 + i], acc, mask);
        std::memcpy(out.bytes + 16 * i, &row, 16);
    }
    put(out.bytes + 12, readAt(a.bytes + 12) & readAt(b.bytes + 12));
    return out;
}

// An intermediate product only feeds later multiplies through RAM. VF9..12.w
// never change. With ordinary operands no VU clamp can fire and VF0.w=1
// reduces the translation step to a single add. Preserve all inherited padding bytes.
Matrix boneProduct(const Matrix &a, const uint8_t *b, R5900Context &c)
{
    if (readAt<U>(reinterpret_cast<const uint8_t *>(c.vu0_vf) + 12) == 0x3f800000)
    {
        alignas(16) float left[16], right[16], out[16];
        std::memcpy(left, a.bytes, 64);
        std::memcpy(right, b, 64);
        // A magnitude below 2^60 bounds each product by 2^120 and
        // the three-term sum plus translation by 2^122. No VU saturation.
        __m128i peak = _mm_setzero_si128();
        for (int i = 0; i < 4; ++i)
        {
            auto absBits = [](const float *row) {
                return _mm_and_si128(_mm_castps_si128(_mm_load_ps(row)), _mm_set1_epi32(0x7fffffff));
            };
            peak = _mm_max_epi32(peak, _mm_max_epi32(absBits(left + i * 4), absBits(right + i * 4)));
        }
        auto large = _mm_cmpgt_epi32(peak, _mm_set1_epi32(0x5d7fffff));
        if (!(_mm_movemask_ps(_mm_castsi128_ps(large)) & 7))
        {
            p3fes_rw_matrix_math::multiplyPlainAffine(left, right, out);
            Matrix result;
            std::memcpy(result.bytes, out, 64);
            put(result.bytes + 12, readAt(a.bytes + 12) & readAt(b + 12));
            for (int row = 1; row < 4; ++row)
                std::memcpy(result.bytes + 16 * row + 12,
                            reinterpret_cast<const uint8_t *>(c.vu0_vf + 9 + row) + 12, 4);
            return result;
        }
    }
    return product(a, readAt<Matrix>(b), c);
}
namespace quick = p3fes_quick_rows;
struct Range
{
    U start, end;
    int node;
};
// Verification only. Save each disjoint write range before running native,
// exchange with the prediction, then run the guest on the original bytes.
struct Expected
{
    uint8_t bytes[limit * 196 + 0x2000 + 512 * 65];
    U local00[limit]{};
    size_t used = 0;
};
struct Order
{
    U used;
    uint16_t at[limit + 48];
};
Order orders[32];
struct Plan
{
    U frames[limit];
    U changedKey, special, state, keyBase, keyStride;
    bool yielded, listClean;
    // Verify only: tree frames outside this hierarchy that 4CF4C0 may rewrite.
    U outside[512], outsideCount;
    float translation[3];
    U sp, count, output, flags, root, first;
    uint8_t rootFlag;
    bool insert;
    Range ranges[limit + 48];
    U used;
    U parents[31]; // matrices the tree goes back to

    bool add(U addr, U size, U align = 4, int node = -1)
    {
        if (addr < 0x1000 || addr % align || size > PS2_RAM_SIZE || addr > PS2_RAM_SIZE - size ||
            used >= limit + 48)
            return false;
        ranges[used++] = {addr, addr + size, node};
        return true;
    }

    // Child +98, next +9C. Lists the frames of the tree that are not in frames[].
    bool collectTree(const uint8_t *ram)
    {
        U known[limit], stack[64], depth = 0, visited = 0;
        std::memcpy(known, frames, count * 4);
        std::sort(known, known + count);
        for (U f = root; f || depth;)
        {
            if (!f)
            {
                f = stack[--depth];
                continue;
            }
            if (f < 0x1000 || f % 16 || f > PS2_RAM_SIZE - 0xa4 || readAt(ram + f + 0xa0) != root ||
                ++visited > limit + 512)
                return false;
            if (!std::binary_search(known, known + count, f))
            {
                if (outsideCount == 512)
                    return false;
                outside[outsideCount++] = f;
            }
            U child = readAt(ram + f + 0x98), next = f == root ? 0 : readAt(ram + f + 0x9c);
            if (next)
            {
                if (depth == 64)
                    return false;
                stack[depth++] = next;
            }
            f = child;
        }
        return true;
    }

    bool run(uint8_t *ram, R5900Context &c, Expected *expected, PS2Runtime *runtime, bool hierarchyOnly = false)
    {
        used = 0;
        insert = yielded = listClean = false;
        outsideCount = 0;
        special = limit;
        root = 0;
        auto fail = [](uint64_t &reason) {
            ++reason;
            return false;
        };
        auto word = [&](U a) { return readAt(ram + a); };
        // specialWhy collects the causes: 1 two look-at nodes, 2 arguments, 4 globals, 8 parent, 16 tree walk.
        auto refuse = [&](U cause) {
            stats.specialWhy |= 1u << cause;
            return fail(stats.special);
        };
        U h = GPR_U32((&c), 4);
        // Anchor the two identity matrices at the same offsets in both layouts.
        // 466EF0 uses incoming SP-40 and SP-80, with its scratch matrix at SP-180.
        sp = GPR_U32((&c), 29) - (hierarchyOnly ? 0x450 : 0x4a0);
        if (!ram || !add(h, 0x24) || !add(sp - 0x50, hierarchyOnly ? 0x4a0 : 0x4f0, 16) || !add(head, 8))
            return fail(stats.pointer);
        flags = word(h);
        if (flags & ~0x7001u)
            return fail(stats.flags);
        count = word(h + 4);
        output = word(h + 8);
        U nodes = word(h + 16), frame = word(h + 20), interp = word(h + 32);
        if (!add(interp, 0x4c))
            return fail(stats.pointer);
        U stride = word(interp + 36), cb = word(interp + 60);
        auto reject = [&](uint64_t &counter, const char *cause, int index = -1) {
            ++stats.hierarchy;
            ++counter;
            // Reserve the eight shape samples for hierarchy failures. Earlier scenes
            // can have thousands of unrelated callback misses.
            if (diagnostics && logged < 8 && std::find(rejected, rejected + logged, h) == rejected + logged)
            {
                rejected[logged++] = h;
                char ops[limit + 1]{};
                U n = std::min(count, limit);
                if (nodes >= 0x1000 && !(nodes & 3) && nodes <= PS2_RAM_SIZE - 16 * n)
                    for (U j = 0; j < n; ++j)
                    {
                        U op = word(nodes + j * 16 + 8);
                        ops[j] = op <= 9 ? char('0' + op) : '?';
                    }
                std::fprintf(stderr,
                             "[p3fes-native-model-matrices] reject h=%08x flags=%08x count=%u stride=%u "
                             "callback=%08x cause=%s node=%d ops=%s\n",
                             h, flags, count, stride, cb, cause, index, ops);
            }
            return false;
        };
        if (!count || count > limit)
            return reject(stats.badCount, "badCount");
        if (!add(output, 64 * count, 16) || !add(nodes, 16 * count))
            return fail(stats.pointer);
        constexpr U globals = 0x9571b0;
        bool wrapped = cb == 0x312c70;
        if (wrapped && !add(globals, 16))
            return fail(stats.pointer);
        U inner = wrapped ? word(globals) : cb;
        if (inner != 0x464760 && inner != 0x4f7470)
        {
            if (!stats.callback)
                firstCallback = inner;
            return fail(stats.callback);
        }
        if (stride < 36 || stride > 4096 || stride % 4)
            return reject(stats.badStride, "badStride");
        if (!add(interp + 0x4c, (count - 1) * stride + 36))
            return fail(stats.pointer);

        U matrixKey = 0, scale = 0;
        changedKey = 0;
        if (wrapped)
        {
            auto matches = [&](U k) {
                U delta = k - (interp + 0x4c);
                return delta < count * stride && delta % stride == 0;
            };
            if (matches(word(globals + 4)))
                matrixKey = word(globals + 4);
            if (matches(word(globals + 8)))
                changedKey = word(globals + 8);
            if (matrixKey || changedKey)
            {
                scale = word(globals + 12);
                if (!add(scale, 12))
                    return fail(stats.scaleFallback);
            }
        }
        keyBase = interp + 0x4c;
        keyStride = stride;
        U frameStart = used;
        bool ordered = true;
        quick::I usual = quick::bits(0xffffffffu); // no key has a denormal number, an infinity or a NaN
        U depth = 0;
        for (U i = 0; i < count; ++i)
        {
            U n = nodes + i * 16, op = word(n + 8);
            if (!hierarchyOnly && word(n) == 0x1389)
            {
                if (special != limit)
                    return refuse(0);
                special = i;
            }
            for (U j = 8; j <= 20; j += 12) // seven numbers, one of them twice
            {
                const quick::I number = quick::absolute(quick::load(ram + interp + 0x4c + i * stride + j));
                usual = quick::both(usual, quick::either(quick::zero(number), quick::within(number, 0x00800000u, 0x7effffffu)));
            }
            if (op > 3)
                return reject(stats.badOp, "badOp", i);
            // 312BE0 reads S+350 on a terminal POP. The epilogue restores
            // s2 at 312C40 before that value can be used.
            if (op == 1 && !depth && i + 1 < count)
                return reject(stats.earlyPop, "earlyPop", i);
            if (op == 2 && depth == 31)
                return reject(stats.pushOverflow, "pushOverflow", i);
            if (op == 1 && depth)
                --depth;
            if (op == 2)
                ++depth;
            U f = frames[i] = word(n + 12);
            if (f && used > frameStart && f < ranges[used - 1].end)
                ordered = false;
            if (f && !add(f, 0xa4, 16, i))
                return fail(stats.pointer);
        }
        if (!quick::allSet(usual))
            return reject(stats.badKey, "badKey");
        if (depth)
            return reject(stats.unclosedPush, "unclosedPush", count - 1);

        U frameEnd = used;
        const U options = GPR_U32((&c), 5), overrideMatrix = GPR_U32((&c), 7);
        state = GPR_U32((&c), 6);
        if (special != limit)
        {
            if (!add(state, 0x48) || (options != state && !add(options, 2, 2)) ||
                (overrideMatrix && !add(overrideMatrix, 64, 16)) || !add(sp - 0x1000, 0xfb0, 16) ||
                !add(0x9571c0, 8))
                return refuse(1);
            U gp = GPR_U32((&c), 28);
            if (!overrideMatrix && !add(gp - 0x7f30, 0x8c))
                return refuse(2);
        }
        auto registerFrame = [&](U f) {
            for (U i = 0; i < count; ++i)
                if (frames[i] == f)
                    return true;
            return add(f, 0xa4, 16);
        };
        if (frame && !registerFrame(frame))
            return fail(stats.pointer);
        U baseFrame = frame, parent = 0;
        bool external = (flags & 1) && word(h + 28) != 0xffffffffu;
        if (external)
        {
            U other = word(h + 24), idx = word(h + 28);
            if (!add(other, 0x24) || idx >= word(other + 4) || idx >= limit ||
                !add(word(other + 8), 64 * (idx + 1), 16))
                return fail(stats.pointer);
            parent = word(other + 8) + idx * 64;
            baseFrame = word(other + 20);
            if (baseFrame && baseFrame != frame && !registerFrame(baseFrame))
                return fail(stats.pointer);
        }
        bool local = flags & 0x4000, update = flags & 0x2000, copy = flags & 0x1000;
        bool needBase = (!external && !local) || (local && update);
        U ancestor = needBase && baseFrame ? word(baseFrame + 4) : 0;
        if (ancestor && !add(ancestor, 0xa4, 16))
            return fail(stats.pointer);
        bool hasFrame = false;
        for (U i = 0; i < count; ++i)
            hasFrame |= frames[i] != 0;
        if (update || (copy && hasFrame))
        {
            if (update && !frame)
                return fail(stats.pointer);
            root = frame ? word(frame + 0xa0) : 0;
            if (update && !root)
                return fail(stats.pointer);
            for (U i = 0; i < count; ++i)
            {
                U f = frames[i];
                if (!f)
                    continue;
                if (!root)
                    root = word(f + 0xa0);
                if (!root || word(f + 0xa0) != root)
                    return reject(stats.mixedRoots, "mixedRoots", i);
            }
            if (root)
            {
                if (root != frame && root != ancestor && root != baseFrame && !registerFrame(root))
                    return fail(stats.pointer);
                rootFlag = ram[root + 3];
                insert = listClean = !(rootFlag & 3);
                if (insert)
                {
                    first = word(head);
                    if ((first != head && !add(first, 8)) || word(first + 4) != head)
                        return fail(stats.pointer);
                }
            }
        }
        if (special != limit && frames[special])
        {
            U p = word(frames[special] + 4);
            if (p && (!root || p < 0x1000 || p % 4 || p > PS2_RAM_SIZE - 0xa4 || word(p + 0xa0) != root ||
                      (copy && !update && special) || ((rootFlag & 1) && !update)))
                return refuse(3);
            // A moving character has a dirty root, and 312A70 then syncs its whole frame
            // tree (4CF4C0). The guest runs that itself on the state the earlier nodes
            // left, all of it already written. It rewrites LTMs and flag bytes only.
            if (p && (rootFlag & 1))
            {
                if (expected && !collectTree(ram))
                    return refuse(4);
                ++stats.synced;
            }
        }
        bool dirty = false;
        if (ancestor)
        {
            U r = word(ancestor + 0xa0);
            if (!r)
                return fail(stats.pointer);
            // A dirty chain may end at the same root that owns the dirty-list link.
            if (r != root && r != ancestor && !add(r, 0xa4, 16))
                return fail(stats.pointer);
            dirty = ram[r + 3] & 3;
            if (dirty)
            {
                U levels = 1;
                for (U a = word(ancestor + 4); a; a = word(a + 4))
                {
                    if (++levels > 32)
                        return reject(stats.ancestorDepth, "ancestorDepth");
                    if (a == ancestor || a == frame || a == baseFrame)
                        return reject(stats.ancestorCycle, "ancestorCycle");
                    if (a != r && a != root && !add(a, 0xa4, 16))
                        return fail(stats.pointer);
                    if (word(a + 0xa0) != r)
                        return reject(stats.ancestorRoot, "ancestorRoot");
                }
            }
        }
        // Ordered frame ranges are already mutually disjoint. Check their
        // envelope against the small fixed set, sorting only ambiguous layouts.
        auto disjoint = [&]() {
            if (!ordered)
                return false;
            for (U i = 0; i < used; ++i)
            {
                if (i >= frameStart && i < frameEnd)
                    continue;
                auto a = ranges[i];
                if (frameStart < frameEnd && a.start < ranges[frameEnd - 1].end &&
                    ranges[frameStart].start < a.end)
                    return false;
                for (U j = 0; j < i; ++j)
                {
                    if (j == frameStart)
                        j = frameEnd;
                    if (j < i && a.start < ranges[j].end && ranges[j].start < a.end)
                        return false;
                }
            }
            return true;
        };
        if (!disjoint())
        {
            // The frames of most characters do not lie one after the other, but they stay where they are: the order found once
            // for a hierarchy is tried first. If the ranges follow each other in it, no two of them overlap.
            Order &known = orders[((h + hierarchyOnly) * 0x9E3779B1u) >> 27];
            bool apart = quickBones() && known.used == used;
            for (U i = 1; apart && i < used; ++i)
                apart = ranges[known.at[i]].start >= ranges[known.at[i - 1]].end;
            if (!apart)
            {
                ++stats.sorted;
                known.used = 0;
                for (U i = 0; i < used; ++i)
                    known.at[i] = static_cast<uint16_t>(i);
                std::sort(known.at, known.at + used, [&](uint16_t a, uint16_t b) { return ranges[a].start < ranges[b].start; });
                for (U i = 1; i < used; ++i)
                {
                    const Range &high = ranges[known.at[i]], &low = ranges[known.at[i - 1]];
                    if (high.start < low.end)
                    {
                        if (scale && (high.start == scale || low.start == scale))
                            return fail(stats.scaleFallback);
                        return reject(stats.overlap, "overlap", high.node >= 0 ? high.node : low.node);
                    }
                }
                known.used = used; // `at` holds every number below `used` once
            }
        }
        // Validation complete. No fallback after this point.
        if (expected)
            visit(
                [&](U a, size_t n) {
                    std::memcpy(expected->bytes + expected->used, ram + a, n);
                    expected->used += n;
                },
                true);
        uint8_t *results = ram + output;
        const auto s = ram + sp;
        Matrix base{};
        if (needBase)
        {
            if (!ancestor)
                base = identity(readAt<Matrix>(s + 0x410));
            else
            {
                base = readAt<Matrix>(ram + ancestor + (dirty ? 16 : 80));
                if (dirty)
                {
                    for (U a = word(ancestor + 4); a; a = word(a + 4))
                    {
                        base = product(base, readAt<Matrix>(ram + a + 16), c);
                    }
                }
            }
        }
        Matrix localIdentity;
        if (!external)
        {
            parent = sp + (local ? 0x3d0 : 0x410);
            if (local)
                localIdentity = identity(readAt<Matrix>(s + 0x3d0));
        }
        if (update && insert)
            rootFlag |= 2;
        if (!update)
            insert = false;
        Matrix m = readAt<Matrix>(s + (hierarchyOnly ? 0x2d0 : 0x290));
        // A stretch of bones: up to the one that the guest does, and the rest
        const bool plainKeys = !scale && quickBones() && readAt<U>(reinterpret_cast<const uint8_t *>(c.vu0_vf) + 12) == 0x3f800000;
        U slowUntil = plainKeys ? 0 : count;
        for (U i = 0; i < count; ++i)
        {
            if (i >= slowUntil && i != special)
            {
                const U end = special != limit && i < special ? special : count;
                Walk before{parent, depth, rootFlag, insert};
                std::memcpy(before.parents, parents, depth * sizeof(U));
                if (stretch(ram, c, i, end, stride, nodes, interp, sp, local, update, copy, base, localIdentity, m, parent, depth, expected))
                {
                    stats.quickBones += end - i;
                    i = end - 1;
                    continue;
                }
                // Something in it is too large for plain arithmetic: once more from the start, the careful way. What was
                // written is written again, and nothing that is read has changed.
                parent = before.parent;
                depth = before.depth;
                rootFlag = before.rootFlag;
                insert = before.insert;
                std::memcpy(parents, before.parents, depth * sizeof(U));
                slowUntil = end;
            }
            U f = frames[i];
            const U key = interp + 0x4c + i * stride;
            if (i == special)
            {
                ++stats.hybrid;
                links([&](U a, const void *p, size_t n) { std::memcpy(ram + a, p, n); });
                insert = false;
                if (needBase)
                    put(s + 0x410, base);
                if (!external && local)
                    put(s + 0x3d0, localIdentity);
                put(s + 0x290, m);
                std::memcpy(s, c.f + 20, 16);
                std::memcpy(s + 16, c.r + 16, 128);
                std::memcpy(s + 144, c.r + 30, 16);
                std::memcpy(s + 160, c.r + 31, 8);
                put(s + 0x110, overrideMatrix);
                put(s + 0x11c, options);
                put(s + 0xf0, flags & 0x2000);
                put(s + 0xb0, uint64_t(flags & 0x4000));
                put(s + 0xc0, uint64_t(flags & 0x1000));
                put(s + 0xd0, uint64_t(stride));
                put(s + 0xe0, uint64_t(cb));
                std::memcpy(s + 0x354, parents, depth * 4);
                U ret = GPR_U32((&c), 31);
                SET_GPR_U32((&c), 16, key);
                SET_GPR_U32((&c), 17, output + 64 * i);
                SET_GPR_U32((&c), 18, parent);
                SET_GPR_U32((&c), 19, state);
                SET_GPR_U32((&c), 20, h);
                SET_GPR_U32((&c), 21, flags);
                SET_GPR_U32((&c), 22, sp + 0x354 + 4 * depth);
                SET_GPR_U32((&c), 23, nodes + 16 * i);
                SET_GPR_U32((&c), 29, sp);
                SET_GPR_U32((&c), 30, i);
                c.pc = 0x311a54;
                {
                    // The loop reads count only at 312C10. Restore it even
                    // on unwind. A yield leaves a complete guest continuation:
                    // the ordinary dispatcher finishes ALL remaining nodes.
                    struct Restore
                    {
                        uint8_t *p;
                        U n;
                        ~Restore()
                        {
                            put(p, n);
                        }
                    } restore{ram + h + 4, count};
                    put(ram + h + 4, i + 1);
                    original(ram, &c, runtime);
                }
                if (c.pc != ret || GPR_U32((&c), 29) != sp + 0x4a0)
                {
                    yielded = true;
                    ++stats.interrupted;
                    return true;
                }
                if (root)
                    rootFlag = ram[root + 3];
                m = readAt<Matrix>(s + 0x290);
                if (expected)
                    expected->local00[i] = readAt(m.bytes);
            }
            else
            {
                apply(m, ram + key);
                if (key == changedKey)
                {
                    // 312CA0..DC mutates the key before apply. The two proven
                    // callbacks only copy these words, so patch both destinations.
                    for (U j = 0; j < 3; ++j)
                        translation[j] = FPU_MUL_S(readAt<float>(ram + key + 24 + 4 * j),
                                                   readAt<float>(ram + scale + 4 * j));
                    std::memcpy(m.bytes + 48, translation, 12);
                    std::memcpy(ram + key + 24, translation, 12);
                }
                if (key == matrixKey)
                {
                    // RwMatrixScale(mode=1), 4C3460..4C34D8, then 4C35A0.
                    for (U row = 0; row < 3; ++row)
                    {
                        const float factor = readAt<float>(ram + scale + 4 * row);
                        for (U col = 0; col < 3; ++col)
                        {
                            auto p = m.bytes + 16 * row + 4 * col;
                            put(p, FPU_MUL_S(readAt<float>(p), factor));
                        }
                    }
                    put(m.bytes + 12, readAt(m.bytes + 12) & 0xfffdfffcu);
                }
                if (expected)
                    expected->local00[i] = readAt(m.bytes);
                const uint8_t *par = ram + parent;
                if (parent == sp + 0x3d0)
                    par = localIdentity.bytes;
                else if (parent == sp + 0x410)
                    par = base.bytes;
                Matrix value = boneProduct(m, par, c);
                put(results + i * 64, value);
                if (f && (update || copy))
                {
                    if (copy)
                    {
                        put(ram + f + 16, m);
                    }
                    if (copy && !update)
                    {
                        if (!(rootFlag & 3))
                            insert = true;
                        rootFlag |= 3;
                    }
                    uint8_t frameFlag = f == root ? rootFlag : ram[f + 3];
                    if (update)
                    {
                        Matrix world = local ? boneProduct(value, base.bytes, c) : value;
                        put(ram + f + 80, world);
                        frameFlag = (frameFlag & ~4) | 8;
                    }
                    else if (copy)
                        frameFlag |= 12;
                    if (f == root)
                        rootFlag = frameFlag;
                    else
                        ram[f + 3] = frameFlag;
                }
            }
            switch (word(nodes + i * 16 + 8))
            {
            case 2:
                parents[depth++] = parent;
                [[fallthrough]];
            case 0:
                parent = output + i * 64;
                break;
            case 1:
                if (depth)
                    parent = parents[--depth];
                break;
            }
        }
        links([&](U a, const void *p, size_t n) { std::memcpy(ram + a, p, n); });
        SET_GPR_U32((&c), 2, 1);
        c.pc = GPR_U32((&c), 31);
        return true;
    }

    struct Walk
    {
        U parent, depth;
        uint8_t rootFlag;
        bool insert;
        U parents[31];
    };
    // Bones `from` to `to`, as the loop in run() does them. False: some number was not plain, start again.
    bool stretch(uint8_t *ram, const R5900Context &c, U from, U to, U stride, U nodes, U interp, U sp, bool local, bool update, bool copy,
                 const Matrix &base, const Matrix &localIdentity, Matrix &m, U &parent, U &depth, Expected *expected)
    {
        using namespace quick;
        const I corner = lanes(0u, 0u, 0u, 0xffffffffu);
        // fourth lanes: of the matrix from the key (kept from before) and of products
        const V own[3] = {load(m.bytes + 16), load(m.bytes + 32), load(m.bytes + 48)};
        const uint8_t *vf = reinterpret_cast<const uint8_t *>(c.vu0_vf);
        const V made[3] = {load(vf + 160), load(vf + 176), load(vf + 192)};
        const auto place = [&](U p) { return p == sp + 0x3d0 ? localIdentity.bytes : p == sp + 0x410 ? base.bytes : ram + p; };
        const auto take = [&](const uint8_t *p, V *rows) {
            for (int k = 0; k < 4; ++k)
                rows[k] = load(p + 16 * k);
            return readAt(p + 12);
        };
        I plain = bits(0xffffffffu), most = bits(0u);
        V above[4], world[4];
        U aboveFlags = take(place(parent), above), worldFlags = 0u;
        most = size(most, above);
        if (update && local)
        {
            worldFlags = take(base.bytes, world);
            most = size(most, world);
        }
        V one[4];
        for (U i = from; i < to; ++i)
        {
            const uint8_t *key = ram + interp + 0x4c + i * stride;
            if (i + 2 < to && frames[i + 2])
            {
                __builtin_prefetch(ram + frames[i + 2]);
                __builtin_prefetch(ram + frames[i + 2] + 0x40, 1);
            }
            const V q = load(key + 8);
            const I size4 = absolute(q);
            plain = both(plain, either(zero(size4), within(size4, 0x33800000u, 0x40000000u - 0x33800000u)));
            rotation(q, one);
            one[3] = moved(key + 20);
            most = highest(most, absolute(one[3]));
            V value[4];
            quick::product(one, above, value);
            most = size(most, value);
            const U valueFlags = aboveFlags & 3u;
            uint8_t *out = ram + output + i * 64;
            value[1] = pick(corner, made[0], value[1]);
            value[2] = pick(corner, made[1], value[2]);
            value[3] = pick(corner, made[2], value[3]);
            store(out, value[0]);
            put(out + 12, valueFlags);
            for (int k = 1; k < 4; ++k)
                store(out + 16 * k, value[k]);
            const U f = frames[i];
            if (f && (update || copy))
            {
                uint8_t *frame = ram + f;
                uint8_t frameFlag = f == root ? rootFlag : frame[3];
                if (copy)
                {
                    store(frame + 16, one[0]);
                    put(frame + 28, 3u);
                    for (int k = 1; k < 4; ++k)
                        store(frame + 16 + 16 * k, pick(corner, own[k - 1], one[k]));
                    if (!update)
                    {
                        if (!(rootFlag & 3))
                            insert = true;
                        rootFlag |= 3;
                        if (f == root)
                            frameFlag = rootFlag;
                    }
                }
                if (update)
                {
                    if (local)
                    {
                        V placed[4];
                        quick::product(value, world, placed);
                        store(frame + 80, placed[0]);
                        put(frame + 92, valueFlags & worldFlags);
                        for (int k = 1; k < 4; ++k)
                            store(frame + 80 + 16 * k, pick(corner, made[k - 1], placed[k]));
                    }
                    else
                    {
                        store(frame + 80, value[0]);
                        put(frame + 92, valueFlags);
                        for (int k = 1; k < 4; ++k)
                            store(frame + 80 + 16 * k, value[k]);
                    }
                    frameFlag = (frameFlag & ~4) | 8;
                }
                else
                    frameFlag |= 12;
                if (f == root)
                    rootFlag = frameFlag;
                else
                    frame[3] = frameFlag;
            }
            if (expected)
            {
                float first[4];
                store(first, one[0]);
                std::memcpy(&expected->local00[i], first, 4);
            }
            const U op = readAt(ram + nodes + i * 16 + 8);
            if (op == 1)
            {
                if (depth)
                {
                    parent = parents[--depth];
                    aboveFlags = take(place(parent), above);
                }
            }
            else if (op != 3)
            {
                if (op == 2)
                    parents[depth++] = parent;
                parent = output + i * 64;
                aboveFlags = valueFlags;
                for (int k = 0; k < 4; ++k)
                    above[k] = value[k];
            }
        }
        // the fourth lanes do not count
        most = both(most, lanes(0xffffffffu, 0xffffffffu, 0xffffffffu, 0u));
        if (!allSet(both(plain, within(most, 0u, 0x5d7fffffu))))
            return false;
        store(m.bytes, one[0]);
        put(m.bytes + 12, 3u);
        for (int k = 1; k < 4; ++k)
            store(m.bytes + 16 * k, pick(corner, own[k - 1], one[k]));
        return true;
    }

    // Each final byte has one owner, even if a node is the dirty-list root.
    template <class Write> void links(Write write) const
    {
        if (insert)
        {
            U link = root + 8;
            write(link, &first, 4);
            write(link + 4, &head, 4);
            write(first + 4, &link, 4);
            write(head, &link, 4);
        }
        if (root)
            write(root + 3, &rootFlag, 1);
    }
    template <class Write> void visit(Write write, bool stack = false) const
    {
        if (stack && special != limit)
            write(sp - 0x1000, 0x14a0);
        if (special != limit)
            write(state, 0x48);
        if (changedKey)
            write(changedKey + 24, 12);
        write(output, count * 64);
        if (root)
            write(root + 3, 1);
        if (listClean)
        {
            write(root + 8, 8);
            write(head, 4);
            write(first + 4, 4);
        }
        for (U i = 0; i < count; ++i)
        {
            U f = frames[i];
            if (!f)
                continue;
            if (flags & 0x1000)
                write(f + 16, 64);
            if (flags & 0x2000)
                write(f + 80, 64);
            if ((flags & 0x3000) && f != root)
                write(f + 3, 1);
        }
        for (U i = 0; i < outsideCount; ++i)
        {
            write(outside[i] + 80, 64);
            if (outside[i] != root)
                write(outside[i] + 3, 1);
        }
    }
};

void hierarchyHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    static thread_local Plan plan;
    if (ctx) // the matrices of the hierarchy's nodes change, whoever writes them
        if (const U hierarchy = getRegU32(ctx, 4); hierarchy != 0u && hierarchy < PS2_RAM_SIZE - 0x20u)
        {
            const U nodes = readAt(ram + hierarchy + 0x10u);
            ++p3fes_pose_epoch::slot(hierarchy);
            p3fes_pose_epoch::written(ram, nodes != 0u && nodes < PS2_RAM_SIZE - 0x10u ? readAt(ram + nodes + 0xCu) : 0u);
        }
    if (!ctx || ctx->pc != hierarchyEntry || disabled || verifying || !plan.run(ram, *ctx, nullptr, runtime, true))
    {
        ++stats.hierarchyGuest;
        return hierarchyOriginal(ram, ctx, runtime);
    }
    ++stats.hierarchyNative;
    stats.hierarchyBones += plan.count;
}

void hook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (!ctx || ctx->pc != entry)
    {
        ++stats.resumed;
        return original(ram, ctx, runtime);
    }
    // Per-EE-thread storage avoids a count-dependent host stack frame.
    static thread_local bool insideGuest = false;
    if (insideGuest || disabled)
        return original(ram, ctx, runtime);
    struct Guard
    {
        bool &active;
        ~Guard()
        {
            active = false;
        }
    } guard{insideGuest};
    insideGuest = true;
    if (!verifying)
    {
        static thread_local Plan plan;
        if (!plan.run(ram, *ctx, nullptr, runtime))
            return original(ram, ctx, runtime);
        ++stats.native;
        stats.bones += plan.yielded ? plan.special : plan.count;
        return;
    }
    // A nested dispatch must not overwrite the pending verification plan.
    std::unique_ptr<Plan> pending(new Plan);
    std::unique_ptr<Expected> expected(new Expected);
    auto saved = std::make_unique<R5900Context>(*ctx);
    if (!pending->run(ram, *ctx, expected.get(), runtime))
        return original(ram, ctx, runtime);
    ++stats.native;
    stats.bones += pending->yielded ? pending->special : pending->count;
    if (pending->yielded)
        return;
    // Exchange the two contexts without putting a third context on the ARM stack.
    auto live = reinterpret_cast<uint8_t *>(ctx);
    std::swap_ranges(live, live + sizeof(*ctx), reinterpret_cast<uint8_t *>(saved.get()));
    auto &next = *saved;
    size_t offset = 0;
    pending->visit(
        [&](U a, size_t n) {
            std::swap_ranges(ram + a, ram + a + n, expected->bytes + offset);
            offset += n;
        },
        true);
    original(ram, ctx, runtime);
    if (ctx->pc != next.pc &&
        (GPR_U32(ctx, 29) != GPR_U32((&next), 29) || (ctx->pc >= entry && ctx->pc < 0x312c70)))
    {
        ++stats.interrupted;
        return;
    }
    bool ok = true;
    offset = pending->special == limit ? 0 : 0x14a0;
    pending->visit([&](U a, size_t n) {
        auto bytes = expected->bytes + offset;
        offset += n;
        if (!std::memcmp(ram + a, bytes, n))
            return;
        ok = false;
        for (size_t k = 0; k < n && loggedWords < 8; k += 4)
        {
            U guest = 0, predicted = 0;
            size_t len = std::min<size_t>(4, n - k);
            std::memcpy(&guest, ram + a + k, len);
            std::memcpy(&predicted, bytes + k, len);
            if (guest == predicted)
                continue;
            U addr = a + k;
            if (len == 1)
            {
                U aligned = addr & ~3u;
                auto shift = (addr - aligned) * 8;
                guest = readAt(ram + aligned);
                predicted = (guest & ~(255u << shift)) | (predicted << shift);
                addr = aligned;
            }
            int node = -1, element = -1;
            if (addr - pending->output < 64 * pending->count)
            {
                node = (addr - pending->output) / 64;
                element = ((addr - pending->output) % 64) / 4;
            }
            else
                for (U i = 0; i < pending->count; ++i)
                {
                    U f = pending->frames[i];
                    if (f && addr - f < 0x90)
                    {
                        node = i;
                        if (addr >= f + 16)
                            element = ((addr - f - 16) % 64) / 4;
                        break;
                    }
                }
            if (addr - pending->keyBase < pending->count * pending->keyStride && node < 0)
                node = (addr - pending->keyBase) / pending->keyStride;
            if (node < 0 && addr - pending->state < 0x48 && pending->special != limit)
                node = pending->special;
            float q[4]{}, g, v;
            if (node >= 0)
                std::memcpy(q, ram + pending->keyBase + node * pending->keyStride + 8, 16);
            std::memcpy(&g, &guest, 4);
            std::memcpy(&v, &predicted, 4);
            ++loggedWords;
            std::fprintf(stderr,
                         "[p3fes-native-model-matrices] addr=%08x guest=%08x(%.9g) native=%08x(%.9g) node=%d "
                         "element=%d q=(%.9g,%.9g,%.9g,%.9g)\n",
                         addr, guest, g, predicted, v, node, element, q[0], q[1], q[2], q[3]);
            if (node >= 0 && (pending->flags & 0x1000) && pending->frames[node])
            {
                // Distinguish an apply discrepancy from parent propagation.
                volatile float yy = FPU_MUL_S(q[1], q[1]), zz = FPU_MUL_S(q[2], q[2]);
                volatile float sum = FPU_ADD_S(yy, zz);
                volatile float twice = FPU_MUL_S(2.f, sum);
                float diag = FPU_SUB_S(1.f, twice);
                U bits;
                std::memcpy(&bits, &diag, 4);
                std::fprintf(
                    stderr,
                    "[p3fes-native-model-matrices] node=%d local00 guest=%08x native=%08x unscaledEE=%08x\n",
                    node, readAt(ram + pending->frames[node] + 16), expected->local00[node], bits);
            }
        }
    });
    auto compareRegisters = [&](const char *name, const void *guest, const void *native, size_t bytes) {
        if (!std::memcmp(guest, native, bytes))
            return;
        if (ok && stats.mismatches < 12)
            std::fprintf(stderr, "[p3fes-native-model-matrices] register mismatch %s\n", name);
        ok = false;
    };
    compareRegisters("pc", &ctx->pc, &next.pc, sizeof(next.pc));
    compareRegisters("v0", ctx->r + 2, next.r + 2, 8);
    compareRegisters("s0-s7", ctx->r + 16, next.r + 16, 128);
    compareRegisters("gp/sp/fp/ra", ctx->r + 28, next.r + 28, 64);
    compareRegisters("f20-f31", ctx->f + 20, next.f + 20, 48);
    if (ok)
        ++stats.matches;
    else
        ++stats.mismatches;
}
} // namespace

bool install(PS2Runtime &runtime)
{
    auto mode = std::getenv("P3FES_NATIVE_MODEL_MATRICES");
    bool verify = mode && !std::strcmp(mode, "verify");
    if (mode && !verify && std::strcmp(mode, "1"))
        return false;
    auto hierarchy = std::getenv("P3FES_NATIVE_HIERARCHY");
    if (!verify && (!hierarchy || !std::strcmp(hierarchy, "1")) && runtime.hasFunction(hierarchyEntry))
    {
        auto fn = runtime.lookupFunction(hierarchyEntry);
        if (fn && fn != hierarchyHook && (!hierarchyOriginal || hierarchyOriginal == fn) &&
            runtime.replaceFunction(hierarchyEntry, hierarchyHook))
            hierarchyOriginal = fn;
    }
    if (!runtime.hasFunction(entry))
        return false;
    auto fn = runtime.lookupFunction(entry);
    if (fn == hook)
        return original != nullptr;
    if (!fn || (original && original != fn))
        return false;
    original = fn;
    verifying = verify;
    auto diag = std::getenv("P3FES_RESOURCE_DIAG");
    diagnostics = diag && !std::strcmp(diag, "1");
    if (runtime.replaceFunction(entry, hook))
        return true;
    original = nullptr;
    return false;
}
void setQuick(bool on)
{
    quickOff = !on;
}
void setMode(int mode)
{
    disabled = mode == 0;
    verifying = mode == 2;
}
Counters counters()
{
    return stats;
}
void resetCounters()
{
    stats = {};
    loggedWords = logged = firstCallback = 0;
}
void logCounters()
{
    auto diag = std::getenv("P3FES_RESOURCE_DIAG");
    if (!original || !diag || std::strcmp(diag, "1"))
        return;
    using namespace std::chrono;
    auto now = steady_clock::now();
    static auto last = now - seconds(5);
    if (now - last < seconds(5))
        return;
    last = now;
    using L = unsigned long long;
    if (hierarchyOriginal)
        std::fprintf(stderr, "[p3fes-hierarchy] native=%llu guest=%llu bones=%llu | both kinds: in stretches=%llu sorted=%llu\n",
                     L(stats.hierarchyNative), L(stats.hierarchyGuest), L(stats.hierarchyBones), L(stats.quickBones), L(stats.sorted));
    std::fprintf(stderr,
                 "[p3fes-native-model-matrices] native=%llu hybrid=%llu bones=%llu resumed=%llu flags=%llu "
                 "callback=%llu pointer=%llu hierarchy=%llu special=%llu matches=%llu mismatches=%llu "
                 "interrupted=%llu scaleFallback=%llu firstCallback=%08x badCount=%llu badStride=%llu "
                 "badKey=%llu badOp=%llu "
                 "earlyPop=%llu pushOverflow=%llu unclosedPush=%llu mixedRoots=%llu ancestorDepth=%llu "
                 "ancestorCycle=%llu ancestorRoot=%llu overlap=%llu synced=%llu specialWhy=%llx\n",
                 L(stats.native), L(stats.hybrid), L(stats.bones), L(stats.resumed), L(stats.flags),
                 L(stats.callback), L(stats.pointer), L(stats.hierarchy), L(stats.special), L(stats.matches),
                 L(stats.mismatches), L(stats.interrupted), L(stats.scaleFallback), firstCallback,
                 L(stats.badCount), L(stats.badStride), L(stats.badKey), L(stats.badOp), L(stats.earlyPop),
                 L(stats.pushOverflow), L(stats.unclosedPush), L(stats.mixedRoots), L(stats.ancestorDepth),
                 L(stats.ancestorCycle), L(stats.ancestorRoot), L(stats.overlap), L(stats.synced),
                 L(stats.specialWhy));
}
} // namespace p3fes_native_model_matrices
