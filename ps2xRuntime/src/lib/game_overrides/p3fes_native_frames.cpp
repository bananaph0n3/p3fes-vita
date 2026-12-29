#include "p3fes_native_frames.h"
#include "p3fes_native_hanim.h"
#include "p3fes_rw_matrix_math.h"
#include "p3fes_quick_rows.h"
#include "p3fes_pose_epoch.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include "ps2_game_rounding.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace p3fes_native_frames
{
namespace
{
using U = uint32_t;
using Fn = PS2Runtime::RecompiledFunction;
namespace quick = p3fes_quick_rows;
constexpr U kSync = 0x4CF3B0u, kMultiply = 0x4C2F30u, kAddTime = 0x4B7240u, kInterpolate = 0x4F7560u, kSoundControl = 0x51DB00u;
constexpr U kChildren = 0x4CB6E0u, kFindById = 0x315010u; // RwFrameForAllChildren, and a callback that looks for a frame
constexpr U kInterpolateLinear = 0x4B7FD0u, kInterpolateAngle = 0x4B83D0u, kInterpolateHold = 0x314060u;
constexpr U kTask = 0x193EC0u, kTaskCall = 0x19405Cu, kTaskReturn = 0x194064u; // kwlnTaskUpdate, and where it calls the task
constexpr U kFadeReturn = 0x108BF8u; // the call at 0x108BF0
constexpr U kFighterMoves = 0x280DA0u;
constexpr U kSyncDirty = 0x4CF340u, kDirtyFrames = 0x96012Cu; // _rwFrameSyncDirty and its list
Fn g_sync, g_addTime, g_soundControl, g_children, g_task, g_fighterMoves, g_syncDirty, g_pictures[3];
bool g_enabled = true, g_quickTrees = true, g_quickDirty = true; // P3FES_QUICK_TREES=0, P3FES_QUICK_CAMERA_FRAMES=0, live request `new`
unsigned long long g_quick, g_again; // world matrices made in the walk below, and those of them that were made again
unsigned long long g_dirtyTrees, g_dirtyMatrices, g_dirtyCalls, g_dirtyGuest; // at a camera begin: trees, matrices, calls of attached objects, branches for the guest
unsigned long long g_why[5]; // animations for the guest: other data, another function, a loop, a callback, no next key
unsigned long long g_matrices, g_guestMatrices, g_animations, g_guestAnimations, g_guestKeys, g_soundSkipped, g_searches, g_tasks, g_turnsEnded;
U g_fighterFrames = 0u, g_fighterSteps = 0u;

U word(const uint8_t *ram, U a) { U v; std::memcpy(&v, ram + a, 4u); return v; }
float real(const uint8_t *ram, U a) { float v; std::memcpy(&v, ram + a, 4u); return v; }
template <class T> void put(uint8_t *ram, U a, T v) { std::memcpy(ram + a, &v, sizeof v); }
bool inRam(U a, U size, U align) { return a >= 0x1000u && a % align == 0u && size <= PS2_RAM_SIZE && a <= PS2_RAM_SIZE - size; }

// Calls guest code from a hook and comes back after it returned. A generated function can yield inside a loop.
void call(U function, U a0, U a1, U a2, U a3, uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const auto r4 = ctx->r[4], r5 = ctx->r[5], r6 = ctx->r[6], r7 = ctx->r[7], r31 = ctx->r[31];
    const U back = getRegU32(ctx, 31), pc = ctx->pc;
    SET_GPR_U32(ctx, 4, a0);
    SET_GPR_U32(ctx, 5, a1);
    SET_GPR_U32(ctx, 6, a2);
    SET_GPR_U32(ctx, 7, a3);
    ctx->pc = function;
    for (U n = 0u; n < 65536u; ++n)
    {
        runtime->lookupFunction(ctx->pc)(ram, ctx, runtime);
        if (ctx->pc == back || !runtime->hasFunction(ctx->pc))
            break;
    }
    ctx->r[4] = r4;
    ctx->r[5] = r5;
    ctx->r[6] = r6;
    ctx->r[7] = r7;
    ctx->r[31] = r31;
    ctx->pc = pc;
}

// RwMatrixMultiply(frame + 0x50, frame + 0x10, parent + 0x50) as 0x4C2F30 leaves it: the first fourth lane holds the
// flags, the others what VF10 to VF12 have there.
void worldMatrix(uint8_t *ram, U frame, R5900Context *ctx, PS2Runtime *runtime)
{
    const U parent = word(ram, frame + 4u) + 0x50u;
    alignas(16) float unit[4];
    _mm_store_ps(unit, ctx->vu0_vf[0]);
    if (inRam(parent, 64u, 16u) && unit[3] == 1.0f)
    {
        p3fes_rw_matrix_math::Matrix local, above, result{};
        std::memcpy(local.data(), ram + frame + 0x10u, 64u);
        std::memcpy(above.data(), ram + parent, 64u);
        if (p3fes_rw_matrix_math::multiply(local, above, result))
        {
            for (U column = 1u; column < 4u; ++column)
                std::memcpy(&result[column * 4u + 3u], reinterpret_cast<const uint8_t *>(&ctx->vu0_vf[9u + column]) + 12u, 4u);
            const U flags = word(ram, frame + 0x1Cu) & word(ram, parent + 0xCu);
            std::memcpy(&result[3], &flags, 4u);
            std::memcpy(ram + frame + 0x50u, result.data(), 64u);
            ++g_matrices;
            return;
        }
    }
    ++g_guestMatrices;
    call(kMultiply, frame + 0x50u, frame + 0x10u, parent, getRegU32(ctx, 7), ram, ctx, runtime);
}

// Frame: +3 flags (4 = the world matrix is old), +4 parent, +0x98 first child, +0x9C next sibling.
bool sync(uint8_t *ram, U frame, U inherited, U depth, R5900Context *ctx, PS2Runtime *runtime)
{
    for (; frame != 0u; frame = word(ram, frame + 0x9Cu))
    {
        if (depth > 128u || !inRam(frame, 0xA4u, 16u))
            return false;
        const U flags = inherited | ram[frame + 3u];
        if (flags & 4u)
        {
            worldMatrix(ram, frame, ctx, runtime);
            ram[frame + 3u] &= static_cast<uint8_t>(~4u);
        }
        if (const U child = word(ram, frame + 0x98u); child != 0u && !sync(ram, child, flags, depth + 1u, ctx, runtime))
            return false;
    }
    return true;
}

// The same walk without recursion. The matrices stay in the vector unit: a child finds its parent's there, brothers share
// theirs. The numbers are looked at once for up to kBatch frames. If one is outside of what plain arithmetic does exactly, these
// frames are made again in the same order by worldMatrix.
class Walk
{
public:
    Walk(uint8_t *r, R5900Context *c, PS2Runtime *t) : ram(r), ctx(c), runtime(t) { fresh(); }

    bool run(U frame, U inherited)
    {
        struct { U next, inherited; } above[128];
        U depth = 0u;
        for (;;)
        {
            while (frame == 0u)
            {
                if (depth == 0u)
                    return settle(), true;
                --depth;
                frame = above[depth].next;
                inherited = above[depth].inherited;
            }
            if (!inRam(frame, 0xA4u, 16u))
                return settle(), false;
            const U flags = inherited | ram[frame + 3u];
            const U child = word(ram, frame + 0x98u), next = word(ram, frame + 0x9Cu);
            if (const U soon = child != 0u ? child : next; soon < PS2_RAM_SIZE - 0xA4u)
                for (U line = 0u; line < 0xA0u; line += 0x20u)
                    __builtin_prefetch(ram + soon + line);
            if (flags & 4u)
            {
                make(frame);
                ram[frame + 3u] &= static_cast<uint8_t>(~4u);
            }
            if (child == 0u)
            {
                frame = next;
                continue;
            }
            if (depth == 128u) // deeper than any skeleton: that branch with a walk of its own
            {
                settle();
                if (!Walk(ram, ctx, runtime).run(child, flags))
                    return false;
                fresh();
                frame = next;
                continue;
            }
            above[depth++] = {next, inherited};
            frame = child;
            inherited = flags;
        }
    }

protected:
    static constexpr U kBatch = 32u;

    void fresh() // after guest code may have run
    {
        upAt = ownAt = count = 0u;
        usual = quick::bits(0xffffffffu);
        alignas(16) float unit[4];
        _mm_store_ps(unit, ctx->vu0_vf[0]);
        plain = unit[3] == 1.0f;
        for (int k = 0; k < 3; ++k)
            corners[k] = quick::load(&ctx->vu0_vf[10 + k]);
    }
    void look(const quick::V *rows)
    {
        for (int k = 0; k < 4; ++k)
        {
            const quick::I size = quick::absolute(rows[k]);
            usual = quick::both(usual, quick::either(corner, quick::either(quick::zero(size), quick::within(size, 0x27800000u, 0x28000000u))));
        }
    }
    void settle()
    {
        if (count != 0u && !quick::allSet(usual))
        {
            g_again += count;
            const U all = count;
            for (U i = 0u; i < all; ++i)
                worldMatrix(ram, made[i], ctx, runtime);
            fresh();
        }
        count = 0u;
        usual = quick::bits(0xffffffffu);
    }
    void make(U frame)
    {
        const U parent = word(ram, frame + 4u);
        if (!plain || !inRam(parent + 0x50u, 64u, 16u))
        {
            settle();
            worldMatrix(ram, frame, ctx, runtime);
            return fresh();
        }
        if (parent != upAt)
        {
            if (parent == ownAt)
                for (int k = 0; k < 4; ++k)
                    up[k] = own[k];
            else
                for (int k = 0; k < 4; ++k)
                    up[k] = quick::load(ram + parent + 0x50u + 16u * k);
            upAt = parent;
            look(up);
        }
        quick::V local[4];
        for (int k = 0; k < 4; ++k)
            local[k] = quick::load(ram + frame + 0x10u + 16u * k);
        look(local);
        const U flags = word(ram, frame + 0x1Cu) & word(ram, parent + 0x5Cu);
        quick::product(local, up, own);
        quick::store(ram + frame + 0x50u, own[0]);
        put(ram, frame + 0x5Cu, flags);
        for (int k = 1; k < 4; ++k)
            quick::store(ram + frame + 0x50u + 16u * k, quick::pick(corner, corners[k - 1], own[k]));
        ownAt = frame;
        if (upAt == frame) // its own parent: the next one must see the new matrix
            upAt = 0u;
        ++g_quick;
        made[count++] = frame;
        if (count == kBatch)
        {
            settle();
            // the numbers in `up` belong to the next frames too
            upAt = 0u;
        }
    }

    uint8_t *ram;
    R5900Context *ctx;
    PS2Runtime *runtime;
    const quick::I corner = quick::lanes(0u, 0u, 0u, 0xffffffffu);
    quick::V up[4], own[4], corners[3];
    quick::I usual;
    U upAt, ownAt, count, made[kBatch];
    bool plain;
};

// _rwFrameSyncDirty, at every camera begin: the frame trees in which something moved since the last one. Unlike 0x4CF3B0 it also
// tells the objects that hang on a frame (atomics, lights, cameras: list at +0x90, link +0 next, +8 function). Those calls go to
// the guest with registers and stack as in the middle of the guest's own recursion: one that has to wait goes on there by itself.
class DirtyWalk : Walk
{
public:
    DirtyWalk(uint8_t *r, R5900Context *c, PS2Runtime *t) : Walk(r, c, t)
    {
        for (int i = 0; i < 6; ++i)
            saved[i] = ctx->r[16 + i];
        stack = ctx->r[29];
        back = ctx->r[31];
    }
    void all()
    {
        for (link = word(ram, kDirtyFrames); link != kDirtyFrames; link = word(ram, link))
        {
            root = link - 8u;
            if (!inRam(root, 0xB0u, 16u)) // the guest goes on from here
            {
                outer();
                ctx->pc = 0x4CF364u;
                return g_syncDirty(ram, ctx, runtime);
            }
            rootFlags = ram[root + 3u];
            ++g_dirtyTrees;
            if ((rootFlags & 1u) == 0u) // only the objects
            {
                ++g_dirtyGuest;
                outer();
                if (!go(0x4CF1B0u, 0x4CF364u, 0x4CF36Cu, root, getRegU32(ctx, 5)))
                    return;
                home();
                fresh();
            }
            else if (!tree())
                return;
        }
        put(ram, kDirtyFrames, kDirtyFrames);
        put(ram, kDirtyFrames + 4u, kDirtyFrames);
        SET_GPR_U32(ctx, 2, 1u);
        SET_GPR_U32(ctx, 3, 0x960000u);
        ctx->pc = getRegU32(ctx, 31);
    }

private:
    static constexpr U kLevels = 40u;
    struct Level { U frame, inherited, flags; };

    // False: the guest goes on by itself.
    bool tree()
    {
        depth = 0u;
        if (rootFlags & 4u)
            std::memcpy(ram + root + 0x50u, ram + root + 0x10u, 64u);
        if (word(ram, root + 0x90u) != root + 0x90u && !tellObjects(root, 20, 0x4CF204u))
            return false;
        upAt = ownAt = 0u;
        U frame = word(ram, root + 0x98u), inherited = rootFlags & 4u;
        for (;;)
        {
            while (frame == 0u)
            {
                if (depth == 0u)
                {
                    settle();
                    ram[root + 3u] = static_cast<uint8_t>(rootFlags & 0xF0u);
                    return true;
                }
                --depth;
                frame = word(ram, level[depth].frame + 0x9Cu);
                inherited = level[depth].inherited;
            }
            if (depth == kLevels || !inRam(frame, 0xB0u, 16u)) // this frame and its brothers behind it
            {
                settle();
                ++g_dirtyGuest;
                inner();
                const U from = depth == 0u ? 0x4CF224u : 0x4CF03Cu;
                if (!go(0x4CEFB0u, from, from + 8u, frame, inherited))
                    return false;
                home();
                fresh();
                frame = 0u;
                continue;
            }
            const U flags = inherited | ram[frame + 3u];
            if (const U soon = word(ram, frame + 0x98u) != 0u ? word(ram, frame + 0x98u) : word(ram, frame + 0x9Cu); soon < PS2_RAM_SIZE - 0xB0u)
                for (U line = 0u; line < 0xA0u; line += 0x20u)
                    __builtin_prefetch(ram + soon + line);
            if (flags & 4u)
            {
                make(frame);
                ++g_dirtyMatrices;
            }
            level[depth++] = {frame, inherited, flags};
            if (word(ram, frame + 0x90u) != frame + 0x90u && !tellObjects(frame, 18, 0x4CF00Cu))
                return false;
            ram[frame + 3u] &= static_cast<uint8_t>(~0xCu);
            frame = word(ram, frame + 0x98u);
            inherited = flags;
        }
    }
    bool tellObjects(U frame, int linkRegister, U at)
    {
        settle(); // everything is in memory now
        inner();
        const U list = frame + 0x90u;
        for (U object = word(ram, list); object != list; object = word(ram, object))
        {
            ++g_dirtyCalls;
            SET_GPR_U32(ctx, linkRegister, object);
            const U function = word(ram, object + 8u);
            SET_GPR_U32(ctx, 2, function);
            SET_GPR_U32(ctx, 4, object - 8u);
            SET_GPR_U32(ctx, 31, at + 8u);
            if (!runtime->dispatchGuestBranch(ram, ctx, function, at, at + 8u, PS2Runtime::GuestBranchKind::IndirectCall, "JALR"))
                return false;
        }
        home();
        fresh();
        return true;
    }
    bool go(U target, U at, U ret, U a0, U a1)
    {
        SET_GPR_U32(ctx, 4, a0);
        SET_GPR_U32(ctx, 5, a1);
        SET_GPR_U32(ctx, 31, ret);
        return runtime->dispatchGuestBranch(ram, ctx, target, at, ret, PS2Runtime::GuestBranchKind::DirectCall, "JAL");
    }

    // What the guest functions save at their start: ra at `ra`, s0 and the next ones below it.
    void push(U size, U ra, U to, int registers)
    {
        const U now = getRegU32(ctx, 29) - size;
        const uint64_t value = to;
        std::memcpy(ram + now + ra, to != 0u ? static_cast<const void *>(&value) : static_cast<const void *>(&back), 8u);
        for (int i = 0; i < registers; ++i)
            std::memcpy(ram + now + 16u * static_cast<U>(i), &ctx->r[16 + i], 16u);
        SET_GPR_U32(ctx, 29, now);
    }
    void outer() // inside 0x4CF340
    {
        push(0x30u, 0x20u, 0u, 2);
        SET_GPR_U32(ctx, 16, kDirtyFrames);
        SET_GPR_U32(ctx, 17, link);
    }
    void inner() // and inside 0x4CF1B0, and in 0x4CEFB0 for every level
    {
        outer();
        push(0x60u, 0x50u, 0x4CF36Cu, 5);
        SET_GPR_U32(ctx, 16, rootFlags);
        SET_GPR_U32(ctx, 17, rootFlags & 4u);
        SET_GPR_U32(ctx, 18, root);
        SET_GPR_U32(ctx, 19, root + 0x90u);
        SET_GPR_U32(ctx, 20, root + 0x90u);
        for (U i = 0u; i < depth; ++i)
        {
            const Level &l = level[i];
            push(0x70u, 0x60u, i == 0u ? 0x4CF22Cu : 0x4CF044u, 6);
            SET_GPR_U32(ctx, 16, l.frame + 0x90u);
            SET_GPR_U32(ctx, 17, l.frame + 3u);
            SET_GPR_U32(ctx, 18, l.frame + 0x90u);
            SET_GPR_U32(ctx, 19, l.flags);
            SET_GPR_U32(ctx, 20, l.inherited);
            SET_GPR_U32(ctx, 21, l.frame);
        }
    }
    void home() // as at the start
    {
        for (int i = 0; i < 6; ++i)
            ctx->r[16 + i] = saved[i];
        ctx->r[29] = stack;
        ctx->r[31] = back;
    }

    __m128i saved[6], stack, back;
    U link, root, rootFlags, depth;
    Level level[kLevels];
};

void syncDirtyHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U sp = getRegU32(ctx, 29);
    if (ctx->pc != kSyncDirty || !g_enabled || !g_quickDirty || sp < 0x4000u || !inRam(sp - 0x2000u, 0x2000u, 16u))
        return g_syncDirty(ram, ctx, runtime);
    if (word(ram, kDirtyFrames) != kDirtyFrames)
        return DirtyWalk(ram, ctx, runtime).all();
    put(ram, kDirtyFrames + 4u, kDirtyFrames);
    SET_GPR_U32(ctx, 2, 1u);
    SET_GPR_U32(ctx, 3, 0x960000u);
    ctx->pc = getRegU32(ctx, 31);
}

void syncHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    p3fes_pose_epoch::written(ram, getRegU32(ctx, 4));
    // Doing part of a tree twice gives the same matrices, so the guest can take over from the start.
    if (ctx->pc == kSync && g_enabled && g_quickTrees && Walk(ram, ctx, runtime).run(getRegU32(ctx, 4), getRegU32(ctx, 5)))
    {
        ctx->pc = getRegU32(ctx, 31);
        return;
    }
    if (ctx->pc != kSync || !sync(ram, getRegU32(ctx, 4), getRegU32(ctx, 5), 0u, ctx, runtime))
        return g_sync(ram, ctx, runtime);
    ctx->pc = getRegU32(ctx, 31);
}

// Six values from +8 on. Linear: 0x4B7FD0. Angle: 0x4B83D0, where the first value goes the short way round a circle.
// Hold: 0x314060 keeps the first key.
void interpolateSix(uint8_t *ram, U out, U key0, U key1, float time, U function, uint32_t &fcr31)
{
    if (function == kInterpolateHold)
    {
        std::memmove(ram + out + 8u, ram + key0 + 8u, 24u);
        return;
    }
    const float start = real(ram, key0 + 4u);
    const float part = ps2FpuDivide(fcr31, FPU_SUB_S(time, start), FPU_SUB_S(real(ram, key1 + 4u), start));
    for (U at = 8u; at < 32u; at += 4u)
    {
        const float from = real(ram, key0 + at);
        float way = FPU_SUB_S(real(ram, key1 + at), from);
        if (at == 8u && function == kInterpolateAngle)
        {
            constexpr float pi = 3.1415927410125732f, circle = 6.2831854820251465f;
            if (FPU_C_OLT_S(way, -pi))
                way = FPU_ADD_S(way, circle);
            else if (!FPU_C_OLE_S(way, pi))
                way = FPU_SUB_S(way, circle);
        }
        put(ram, out + at, FPU_ADD_S(FPU_ADD_S(0.0f, from), FPU_MUL_S(part, way)));
    }
}

// Interpolator: +0 animation, +4 time, +8 next key, +0xC callback at +0x14, +0x24 stride of the nodes at +0x4C, +0x28 size
// of a key, +0x2C nodes, +0x44 interpolation function. Node: +0 and +4 the keys around the time.
// Animation: +4 keys, +0xC duration, +0x10 first key, +0x14 own data (offset and scale). Key: +0 previous key, +4 time.
bool addTime(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U self = getRegU32(ctx, 4);
    const float step = ctx->f[12];
    if (!inRam(self, 0x4Cu, 4u))
        return false;
    if (FPU_C_OLE_S(step, 0.0f))
        return true; // time stands still: nothing to do
    const U function = word(ram, self + 0x44u);
    const bool six = function == kInterpolateLinear || function == kInterpolateAngle || function == kInterpolateHold;
    if (function != kInterpolate && !(six && g_enabled))
    {
        static U seen[4];
        for (U &known : seen)
            if (known == function)
                break;
            else if (known == 0u)
            {
                known = function;
                std::fprintf(stderr, "[p3fes-native-frames] animations with the interpolation function %08X stay with the guest\n", function);
                break;
            }
        return ++g_why[1], false;
    }
    const U animation = word(ram, self), stride = word(ram, self + 0x24u), keySize = word(ram, self + 0x28u);
    const U nodes = word(ram, self + 0x2Cu);
    U next = word(ram, self + 8u);
    if (!inRam(animation, 0x18u, 4u) || nodes == 0u || nodes > 512u || stride < 8u || stride > 4096u || stride % 4u != 0u ||
        (six && (stride < 32u || keySize < 32u || keySize % 4u != 0u)) || !inRam(self + 0x4Cu, nodes * stride, 4u) || next == 0u || keySize < 8u || keySize > 256u || keySize % 2u != 0u)
        return ++g_why[next == 0u ? 4 : 0], false;
    const float before = real(ram, self + 4u), due = real(ram, self + 0x14u), time = FPU_ADD_S(before, step);
    if (!FPU_C_OLE_S(time, real(ram, animation + 0xCu)))
        return ++g_why[2], false;
    if (FPU_C_OLT_S(before, due) && !FPU_C_OLT_S(time, due))
        return ++g_why[3], false;
    const U end = word(ram, animation + 0x10u) + word(ram, animation + 4u) * keySize;
    if (next < end && !inRam(next, end - next, 2u))
        return false;

    // The next keys, each the successor of the one that some node has as its second.
    U node = 0u;
    put(ram, self + 4u, time);
    while (next < end)
    {
        const U previous = word(ram, next);
        if (!inRam(previous, 8u, 2u) || !FPU_C_OLE_S(real(ram, previous + 4u), time))
            break;
        U at = 0u, tries = 0u;
        do
        {
            at = self + 0x4Cu + node * stride;
            node = node + 1u < nodes ? node + 1u : 0u;
        } while (word(ram, at + 4u) != previous && ++tries < nodes);
        if (tries == nodes) // the guest would search for ever
            break;
        put(ram, at, previous);
        put(ram, at + 4u, next);
        next += keySize;
        put(ram, self + 8u, next);
    }
    if (six)
    {
        for (U i = 0u, at = self + 0x4Cu; i < nodes; ++i, at += stride)
            interpolateSix(ram, at, word(ram, at), word(ram, at + 4u), time, function, ctx->fcr31);
        return true;
    }
    const U data = word(ram, animation + 0x14u);
    for (U i = 0u, at = self + 0x4Cu; i < nodes; ++i, at += stride)
        if (!p3fes_native_hanim::interpolate(ram, at, word(ram, at), word(ram, at + 4u), data, time))
        {
            ++g_guestKeys;
            ctx->f[12] = time;
            call(kInterpolate, at, word(ram, at), word(ram, at + 4u), data, ram, ctx, runtime);
        }
    return true;
}

// 0x315010 (frame, search): the frame whose id is search[1] goes to search[0]. A match ends the row it is in, not the walk.
bool find(uint8_t *ram, U frame, U offset, U search, U depth)
{
    U count = 0u;
    for (U child = word(ram, frame + 0x98u); child != 0u; child = word(ram, child + 0x9Cu))
    {
        if (depth > 128u || ++count > 4096u || !inRam(child, 0xA0u, 4u) || !inRam(child + offset, 4u, 4u))
            return false;
        if (word(ram, child + offset) == word(ram, search + 4u))
        {
            put(ram, search, child);
            return true;
        }
        if (!find(ram, child, offset, search, depth + 1u))
            return false;
    }
    return true;
}

void childrenHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U frame = getRegU32(ctx, 4), search = getRegU32(ctx, 6), slot = getRegU32(ctx, 28) - 0x45C0u;
    if (ctx->pc != kChildren || getRegU32(ctx, 5) != kFindById || !g_enabled || !inRam(frame, 0xA0u, 4u) || !inRam(search, 8u, 4u) ||
        !inRam(slot, 4u, 4u) || !find(ram, frame, word(ram, slot), search, 0u))
        return g_children(ram, ctx, runtime); // a walk done twice finds the same
    ++g_searches;
    SET_GPR_U32(ctx, 2, frame);
    ctx->pc = getRegU32(ctx, 31);
}

// kwlnTaskUpdate (task): lets one task of the game run for a frame, unless a pause flag leaves it out. +0x1C flags, +0x20
// priority, +0x28 frames, +0x34 its function. Answers 0 when the task is gone.
void taskHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    constexpr U gp = 0x7D2CF0u, padNow = 0x7E0940u, padRead = 0x7E09B0u, padSize = 0x6Cu;
    const U task = getRegU32(ctx, 4), stack = getRegU32(ctx, 29) - 0x20u;
    ps2_game_rounding::keep();
    if (ctx->pc != kTask || !g_enabled || getRegU32(ctx, 28) != gp || !inRam(task, 0x54u, 4u) || !inRam(stack, 0x20u, 16u))
        return g_task(ram, ctx, runtime);
    ++g_tasks;
    const auto done = [&](U result) {
        SET_GPR_U32(ctx, 2, result);
        ctx->pc = getRegU32(ctx, 31);
    };
    const U priority = word(ram, task + 0x20u), flags = word(ram, task + 0x1Cu);
    const auto within = [&](U from, U to) { return priority >= from && priority < to; };
    if (((word(ram, gp - 0x4BD0u) & 0xC0000000u) != 0u && within(0x816u, 0x1CE6u)) || (word(ram, gp - 0x4C64u) != 0u && within(0x833u, 0x103Eu)) ||
        (word(ram, gp - 0x4C60u) != 0u && within(0x1064u, 0x1CDAu)) || (flags & 0x20u) != 0u)
        return done(1u);
    put(ram, gp - 0x4C68u, task);
    if (flags & 0x10u) // no pad for this task: nothing pressed, sticks in the middle
    {
        std::memset(ram + padNow, 0, padSize);
        for (U pad = padNow; pad < padNow + padSize; pad += 54u)
        {
            for (U at : {0x16u, 0x18u, 0x1Cu})
                put(ram, pad + at, static_cast<uint16_t>(0x80u));
            std::memset(ram + pad + 0x1Eu, 0x80, 4u);
        }
    }
    else
        std::memcpy(ram + padNow, ram + padRead, padSize);
    if (const U function = word(ram, task + 0x34u); function != 0u && function != 0xFFFFFFFFu)
    {
        // The guest's own frame, so that a task that has to wait can be taken up again at kTaskReturn by the guest.
        std::memcpy(ram + stack, &ctx->r[16], 16u);
        std::memcpy(ram + stack + 16u, &ctx->r[31], 8u);
        SET_GPR_U32(ctx, 29, stack);
        SET_GPR_U32(ctx, 16, task);
        SET_GPR_U32(ctx, 31, kTaskReturn);
        if (!runtime->dispatchGuestBranch(ram, ctx, function, kTaskCall, kTaskReturn, PS2Runtime::GuestBranchKind::IndirectCall, "JALR"))
            return;
        const int64_t next = GPR_S64(ctx, 2);
        if (next == -1 || getRegU32(ctx, 16) != task || getRegU32(ctx, 29) != stack) // the task ends
            return g_task(ram, ctx, runtime);
        if (next != 0)
            put(ram, task + 0x34u, static_cast<U>(next));
        std::memcpy(&ctx->r[16], ram + stack, 16u);
        uint64_t back;
        std::memcpy(&back, ram + stack + 16u, 8u);
        SET_GPR_U64(ctx, 31, back);
        SET_GPR_U32(ctx, 29, stack + 0x20u);
        if (word(ram, task + 0x1Cu) == 3u)
        {
            put(ram, gp - 0x4C68u, 0u);
            return done(0u);
        }
    }
    put(ram, task + 0x28u, word(ram, task + 0x28u) + 1u);
    put(ram, gp - 0x4C68u, 0u);
    done(1u);
}

void addTimeHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (ctx->pc != kAddTime || !addTime(ram, ctx, runtime))
    {
        g_guestAnimations += ctx->pc == kAddTime;
        return g_addTime(ram, ctx, runtime);
    }
    ++g_animations;
    SET_GPR_U32(ctx, 2, 1u);
    ctx->pc = getRegU32(ctx, 31);
}

void soundControlHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    static U calls = 0u;
    if (ctx->pc == kSoundControl && getRegU32(ctx, 31) == kFadeReturn && calls++ % 30u != 0u)
    {
        ++g_soundSkipped;
        ctx->pc = kFadeReturn; // the caller ignores the result
        return;
    }
    g_soundControl(ram, ctx, runtime);
}

// A fighter's step and turn of a frame (unit): +0x04 place, +0x1C rotation, +0xC8 bit 1 while he turns, +0xD0 the point he
// turns to. The turn ends when less than 0.05 degrees are left. Someone exactly in front of him can be at 180 degrees while
// he looks to -180, and the turn by 360 - 360 = 0 never ends: the attack, and with it the fight, waits for ever. That
// depends on the last digit (see ps2_game_rounding.h). A turn that moves nothing any more is over.
void fighterMovesHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U unit = getRegU32(ctx, 4), back = getRegU32(ctx, 31);
    const bool known = ctx->pc == kFighterMoves && inRam(unit, 0x100u, 4u);
    const auto turning = [&] { return (word(ram, unit + 0xC8u) & 3u) == 2u; }; // and stands
    U before[10];
    ++g_fighterFrames;
    if (known && (word(ram, unit + 0xC8u) & 1u) != 0u)
        ++g_fighterSteps;
    const bool watch = known && turning();
    if (watch)
        std::memcpy(before, ram + unit + 4u, sizeof before); // place to rotation
    g_fighterMoves(ram, ctx, runtime);
    if (watch && ctx->pc == back && turning() && std::memcmp(before, ram + unit + 4u, sizeof before) == 0 &&
        (word(ram, unit + 0x9Cu) & 0x2000u) == 0u)
    {
        put(ram, unit + 0xC8u, static_cast<uint16_t>(word(ram, unit + 0xC8u) & 0xFFFDu));
        ++g_turnsEnded;
    }
}

// Time of a movement in pictures (now, its length, the length of another): seconds / (1/30), and the game compares the whole
// number. The PS2 rounds a division to the nearest number, only its sums and products are cut off (PCSX2 does the same).
// Cut off, 1.4666667 s are 43.999996 pictures: the swing of a weapon that ends at picture 44 never ended, and the game waited
// for ever. See ps2_game_rounding.h.
template <int N> void picturesHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U back = getRegU32(ctx, 31), gp = getRegU32(ctx, 28);
    g_pictures[N](ram, ctx, runtime);
    const float second = inRam(gp - 0x7F1Cu, 4u, 4u) ? real(ram, gp - 0x7F1Cu) : 0.0f;
    if (ctx->pc == back && second > 0.0f) // f1: the seconds
        ctx->f[0] = ps2_game_rounding::quotient(ctx->f[1], second);
}
}

bool install(PS2Runtime &runtime)
{
    if (const char *option = std::getenv("P3FES_NATIVE_FRAMES"); option && *option == '0')
        return false;
    if (const char *option = std::getenv("P3FES_QUICK_TREES"))
        g_quickTrees = *option != '0';
    if (const char *option = std::getenv("P3FES_QUICK_CAMERA_FRAMES"))
        g_quickDirty = *option != '0';
    const auto bind = [&](U address, Fn hook, Fn &original) {
        const Fn current = runtime.hasFunction(address) ? runtime.lookupFunction(address) : nullptr;
        if (!current || current == hook)
            return current != nullptr;
        original = current;
        return runtime.replaceFunction(address, hook);
    };
    const bool frames = bind(kSync, &syncHook, g_sync);
    const bool animations = bind(kAddTime, &addTimeHook, g_addTime);
    const bool sound = bind(kSoundControl, &soundControlHook, g_soundControl);
    const bool search = bind(kChildren, &childrenHook, g_children);
    const bool tasks = bind(kTask, &taskHook, g_task);
    const bool turns = bind(kFighterMoves, &fighterMovesHook, g_fighterMoves);
    const bool pictures = bind(0x318990u, &picturesHook<0>, g_pictures[0]) && bind(0x318870u, &picturesHook<1>, g_pictures[1]) &&
                          bind(0x318910u, &picturesHook<2>, g_pictures[2]);
    const bool dirty = bind(kSyncDirty, &syncDirtyHook, g_syncDirty);
    return frames && animations && sound && search && tasks && turns && dirty && pictures;
}

void setQuickTrees(bool on) { g_quickTrees = on; }
void setQuickDirty(bool on) { g_quickDirty = on; }
uint32_t fighterFrames() { return g_fighterFrames; }
uint32_t fighterSteps() { return g_fighterSteps; }
void setEnabled(bool enabled) { g_enabled = enabled; }

void logCounters()
{
    std::fprintf(stderr, "[p3fes-native-frames] matrices=%llu guest=%llu animations=%llu guest=%llu (keys %llu) sound commands left out=%llu searches=%llu tasks=%llu turns ended=%llu rounding put back=%u | guest why: data %llu function %llu loop %llu callback %llu no key %llu | trees: quick=%llu again=%llu | camera begin: trees=%llu matrices=%llu calls=%llu for the guest=%llu\n",
                 g_matrices, g_guestMatrices, g_animations, g_guestAnimations, g_guestKeys, g_soundSkipped, g_searches, g_tasks, g_turnsEnded, static_cast<unsigned>(ps2_game_rounding::g_lost), g_why[0], g_why[1], g_why[2],
                 g_why[3], g_why[4], g_quick, g_again, g_dirtyTrees, g_dirtyMatrices, g_dirtyCalls, g_dirtyGuest);
}
}
