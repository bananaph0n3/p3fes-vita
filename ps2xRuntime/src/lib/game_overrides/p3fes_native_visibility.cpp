#include "p3fes_native_visibility.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace p3fes_native_visibility
{
namespace
{
using U = uint32_t;
using Fn = PS2Runtime::RecompiledFunction;
constexpr U kSphere = 0x4912B0u, kFrustum = 0x4C9DF0u, kFieldPart = 0x1AD220u;
constexpr U kRwGlobals = 0x960070u, kTransformPoint = 0x4E3EC0u, kRwGp = 0x7D2CF0u;
Fn g_sphere, g_frustum, g_fieldPart;
bool g_enabled = true;
unsigned long long g_known, g_moved, g_guestSpheres, g_seen, g_unseen, g_guestTests, g_partsSkipped;

U word(const uint8_t *ram, U a) { U v; std::memcpy(&v, ram + a, 4u); return v; }
float real(const uint8_t *ram, U a) { float v; std::memcpy(&v, ram + a, 4u); return v; }
bool inRam(U a, U size) { return a >= 0x1000u && a % 4u == 0u && a <= PS2_RAM_SIZE - size; }

// Atomic: +3 flags (1 = the world sphere is old), +4 frame, +0x1C sphere, +0x2C world sphere, +0x4C flags (2 = the sphere
// comes from two morph targets). Frame: +0x50 world matrix, +0xA0 root, whose byte +3 has 1 = matrices are old, 2 = its
// objects have to hear of it. False: the guest has to do it.
bool sphere(uint8_t *ram, U atomic)
{
    if (!inRam(atomic, 0x50u) || (word(ram, atomic + 0x4Cu) & 2u))
        return false;
    const U frame = word(ram, atomic + 4u);
    if (!inRam(frame, 0xA4u) || !inRam(word(ram, frame + 0xA0u), 4u))
        return false;
    const U state = ram[word(ram, frame + 0xA0u) + 3u] & 3u;
    if (state == 0u && !(ram[atomic + 3u] & 1u))
    {
        ++g_known;
        return true;
    }
    if ((state & 1u) || word(ram, kRwGlobals + word(ram, kRwGp - 0x43E0u) + 8u) != kTransformPoint)
        return false;
    const float *m = reinterpret_cast<const float *>(ram + frame + 0x50u);
    const __m128 rows[4]{_mm_loadu_ps(m), _mm_loadu_ps(m + 4), _mm_loadu_ps(m + 8), _mm_loadu_ps(m + 12)};
    __m128 sum = PS2_VMUL(rows[0], _mm_set1_ps(real(ram, atomic + 0x1Cu)));
    sum = PS2_VADD(sum, PS2_VMUL(rows[1], _mm_set1_ps(real(ram, atomic + 0x20u))));
    sum = PS2_VADD(sum, PS2_VMUL(rows[2], _mm_set1_ps(real(ram, atomic + 0x24u))));
    sum = PS2_VADD(sum, PS2_VMUL(rows[3], _mm_set1_ps(1.0f)));
    alignas(16) float centre[4];
    _mm_store_ps(centre, sum);
    float radius = real(ram, atomic + 0x28u);
    if ((word(ram, frame + 0x5Cu) & 3u) != 3u)
    {
        const auto length = [&](int row) {
            const float x = m[row * 4], y = m[row * 4 + 1], z = m[row * 4 + 2];
            return FPU_ADD_S(FPU_ADD_S(FPU_MUL_S(y, y), FPU_MUL_S(x, x)), FPU_MUL_S(z, z));
        };
        float longest = length(0);
        const float second = length(1), third = length(2);
        const float other = FPU_C_OLT_S(second, third) ? third : second;
        if (FPU_C_OLT_S(longest, other))
            longest = other;
        radius = FPU_MUL_S(radius, FPU_SQRT_S(longest));
    }
    std::memcpy(ram + atomic + 0x2Cu, centre, 12u);
    std::memcpy(ram + atomic + 0x38u, &radius, 4u);
    ram[atomic + 3u] &= 0xFEu;
    ++g_moved;
    return true;
}

// 0 outside, 1 on the edge, 2 inside, -1 for the guest. Camera: six planes from +0x94, 0x14 apart, each a normal and a
// distance. The sphere is outside a plane when its centre lies further out than its radius.
int frustum(const uint8_t *ram, U camera, U ball)
{
    if (!inRam(camera, 0x94u + 6u * 0x14u) || !inRam(ball, 16u))
        return -1;
    const auto plane = [&](U i) { return _mm_loadu_ps(reinterpret_cast<const float *>(ram + camera + 0x94u + i * 0x14u)); };
    const __m128 x = _mm_set1_ps(real(ram, ball)), y = _mm_set1_ps(real(ram, ball + 4u)), z = _mm_set1_ps(real(ram, ball + 8u));
    const float r = real(ram, ball + 12u);
    const __m128 radius = _mm_set1_ps(r), inner = _mm_set1_ps(-r);
    const auto test = [&](__m128 a, __m128 b, __m128 c, __m128 d, int &out, int &edge) {
        _MM_TRANSPOSE4_PS(a, b, c, d);
        const __m128 distance = _mm_sub_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(y, b), _mm_mul_ps(x, a)), _mm_mul_ps(z, c)), d);
        // Huge and invalid values are for the guest.
        const __m128 size = _mm_andnot_ps(_mm_set1_ps(-0.0f), distance);
        if (_mm_movemask_ps(_mm_cmplt_ps(size, _mm_set1_ps(1e30f))) != 15)
            return false;
        out |= _mm_movemask_ps(_mm_cmpgt_ps(distance, radius));
        edge |= _mm_movemask_ps(_mm_cmpgt_ps(distance, inner));
        return true;
    };
    int out = 0, edge = 0;
    if (!(r < 1e30f && r > -1e30f) || !test(plane(0), plane(1), plane(2), plane(3), out, edge))
        return -1;
    if (out)
        return 0;
    if (!test(plane(4), plane(5), plane(4), plane(5), out, edge))
        return -1;
    return out ? 0 : edge ? 1 : 2;
}

void sphereHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U atomic = getRegU32(ctx, 4);
    if (ctx->pc != kSphere || !g_enabled || !sphere(ram, atomic))
    {
        ++g_guestSpheres;
        return g_sphere(ram, ctx, runtime);
    }
    SET_GPR_U32(ctx, 2, atomic + 0x2Cu);
    ctx->pc = getRegU32(ctx, 31);
}

void frustumHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const int result = ctx->pc == kFrustum && g_enabled ? frustum(ram, getRegU32(ctx, 4), getRegU32(ctx, 5)) : -1;
    if (result < 0)
    {
        ++g_guestTests;
        return g_frustum(ram, ctx, runtime);
    }
    ++(result ? g_seen : g_unseen);
    SET_GPR_U32(ctx, 2, static_cast<U>(result));
    ctx->pc = getRegU32(ctx, 31);
}

// (pointer to the part, line, result): asks for the triangles the line meets if the camera sees the part.
void fieldPartHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U list = getRegU32(ctx, 4);
    if (ctx->pc == kFieldPart && g_enabled && inRam(list, 4u))
        if (const U atomic = word(ram, list); sphere(ram, atomic) && frustum(ram, word(ram, kRwGlobals), atomic + 0x2Cu) == 0)
        {
            ++g_partsSkipped;
            SET_GPR_U32(ctx, 2, 0u);
            ctx->pc = getRegU32(ctx, 31);
            return;
        }
    g_fieldPart(ram, ctx, runtime);
}
}

bool install(PS2Runtime &runtime)
{
    if (const char *option = std::getenv("P3FES_NATIVE_VISIBILITY"); option && *option == '0')
        return false;
    const auto bind = [&](U address, Fn hook, Fn &original) {
        const Fn current = runtime.hasFunction(address) ? runtime.lookupFunction(address) : nullptr;
        if (!current || current == hook)
            return current != nullptr;
        original = current;
        return runtime.replaceFunction(address, hook);
    };
    const bool spheres = bind(kSphere, &sphereHook, g_sphere);
    const bool tests = bind(kFrustum, &frustumHook, g_frustum);
    const bool parts = bind(kFieldPart, &fieldPartHook, g_fieldPart);
    return spheres && tests && parts;
}

int seen(uint8_t *ram, uint32_t camera, uint32_t atomic)
{
    return g_enabled && sphere(ram, atomic) ? frustum(ram, camera, atomic + 0x2Cu) : -1;
}

void setEnabled(bool enabled) { g_enabled = enabled; }

void logCounters()
{
    std::fprintf(stderr, "[p3fes-native-visibility] spheres known=%llu moved=%llu guest=%llu | tests seen=%llu unseen=%llu guest=%llu | field parts skipped=%llu\n",
                 g_known, g_moved, g_guestSpheres, g_seen, g_unseen, g_guestTests, g_partsSkipped);
}
}
