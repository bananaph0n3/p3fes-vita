#include "p3fes_native_hanim.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace p3fes_native_hanim
{
namespace
{
constexpr uint32_t kInterpolateAddress = 0x004F7560u;
using GuestFunction = PS2Runtime::RecompiledFunction;
std::unordered_map<uint32_t, GuestFunction> g_originals;
uint64_t g_native = 0u;
uint64_t g_guestFallbacks = 0u;
uint64_t g_installFailures = 0u;

float readFloat(const uint8_t *rdram, uint32_t address)
{
    float value;
    std::memcpy(&value, rdram + address, 4u);
    return value;
}

bool inRange(uint32_t address, uint32_t size) { return address != 0u && address <= PS2_RAM_SIZE - size; }

// Four numbers of 16 bits: sign, four bits of exponent, eleven of fraction.
__m128 unpack(__m128i halves)
{
    const __m128i h = _mm_unpacklo_epi16(halves, _mm_setzero_si128());
    const __m128i magnitude = _mm_and_si128(h, _mm_set1_epi32(0x7FFF));
    const __m128i sign = _mm_slli_epi32(_mm_and_si128(h, _mm_set1_epi32(0x8000)), 16);
    const __m128i number = _mm_or_si128(_mm_slli_epi32(magnitude, 12), _mm_set1_epi32(0x38000000));
    return _mm_castsi128_ps(_mm_or_si128(sign, _mm_andnot_si128(_mm_cmpeq_epi32(magnitude, _mm_setzero_si128()), number)));
}

// Two sines at once for angles from 0 to pi / 2, within 2e-7.
__m128 sine(__m128 x)
{
    const __m128 square = _mm_mul_ps(x, x);
    __m128 sum = _mm_set1_ps(-2.5052108e-8f);
    for (float next : {2.7557319e-6f, -1.9841270e-4f, 8.3333333e-3f, -1.6666667e-1f})
        sum = _mm_add_ps(_mm_mul_ps(sum, square), _mm_set1_ps(next));
    return _mm_add_ps(x, _mm_mul_ps(_mm_mul_ps(x, square), sum));
}
}

// Weights of the two keys on the arc between them: sin((1 - u) angle) / sin(angle) and sin(u angle) / sin(angle).
void arcWeights(float dot, float u, float &weight0, float &weight1)
{
    // acos(x) = sqrt(1 - x) * polynomial (Abramowitz and Stegun 4.4.46, within 2e-8), sin(acos(x)) = sqrt(1 - x) * sqrt(1 + x).
    float sum = -0.0012624911f;
    for (float next : {0.0066700901f, -0.0170881256f, 0.0308918810f, -0.0501743046f, 0.0889789874f, -0.2145988016f, 1.5707963050f})
        sum = sum * dot + next;
    const float root = std::sqrt(1.0f - dot), angle = root * sum;
    const float reciprocal = 1.0f / (root * std::sqrt(1.0f + dot));
    alignas(16) float weights[4];
    _mm_store_ps(weights, _mm_mul_ps(sine(_mm_mul_ps(_mm_set_ps(0.0f, 0.0f, u, 1.0f - u), _mm_set1_ps(angle))), _mm_set1_ps(reciprocal)));
    weight0 = weights[0];
    weight1 = weights[1];
}

namespace
{
void originalHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (!ctx)
        return;
    if (!interpolate(rdram, ctx))
    {
        ++g_guestFallbacks;
        const auto found = g_originals.find(kInterpolateAddress);
        if (found != g_originals.end() && found->second)
            found->second(rdram, ctx, runtime);
    }
}
}

bool interpolate(uint8_t *rdram, R5900Context *ctx)
{
    if (!rdram || !ctx ||
        !interpolate(rdram, getRegU32(ctx, 4), getRegU32(ctx, 5), getRegU32(ctx, 6), getRegU32(ctx, 7), ctx->f[12]))
        return false;
    ctx->pc = getRegU32(ctx, 31);
    return true;
}

bool interpolate(uint8_t *rdram, uint32_t out, uint32_t key0, uint32_t key1, uint32_t transform, float t)
{
    if (!inRange(out, 36u) || !inRange(key0, 24u) || !inRange(key1, 24u) || !inRange(transform, 24u))
        return false;
    const float t0 = readFloat(rdram, key0 + 4u);
    const float u = (t - t0) / (readFloat(rdram, key1 + 4u) - t0);

    const auto half = [&](uint32_t address) { return unpack(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(rdram + address))); };
    const __m128 q0 = half(key0 + 8u);
    __m128 q1 = half(key1 + 8u);
    const __m128 p0 = half(key0 + 16u), p1 = half(key1 + 16u); // the fourth number is not part of the key

    const __m128 products = _mm_mul_ps(q0, q1);
    const __m128 pairs = _mm_add_ps(products, _mm_movehl_ps(products, products));
    float dot = _mm_cvtss_f32(_mm_add_ss(pairs, _mm_shuffle_ps(pairs, pairs, _MM_SHUFFLE(1, 1, 1, 1))));
    if (dot < 0.0f)
    {
        dot = -dot;
        q1 = _mm_xor_ps(q1, _mm_set1_ps(-0.0f));
    }
    // The guest routine has a linear branch for keys that nearly agree.
    float weight0 = 1.0f - u, weight1 = u;
    if (!(dot >= 0.999f))
        arcWeights(dot, u, weight0, weight1);
    const __m128 turn = _mm_add_ps(_mm_mul_ps(q0, _mm_set1_ps(weight0)), _mm_mul_ps(q1, _mm_set1_ps(weight1)));

    const __m128 offset = _mm_loadu_ps(reinterpret_cast<const float *>(rdram + transform));
    const __m128 scale = _mm_set_ps(0.0f, readFloat(rdram, transform + 20u), readFloat(rdram, transform + 16u), readFloat(rdram, transform + 12u));
    const __m128 place = _mm_add_ps(_mm_mul_ps(_mm_add_ps(p0, _mm_mul_ps(_mm_sub_ps(p1, p0), _mm_set1_ps(u))), scale), offset);

    // Anything infinite or not a number on the way here shows in the results. The fourth lane of `place` is no result.
    const __m128i exponent = _mm_set1_epi32(0x7F800000);
    const auto odd = [&](__m128 v) { return _mm_cmpeq_epi32(_mm_and_si128(_mm_castps_si128(v), exponent), exponent); };
    const __m128i oddPlace = _mm_and_si128(odd(place), _mm_set_epi32(0, -1, -1, -1));
    if (_mm_movemask_epi8(_mm_or_si128(odd(turn), oddPlace)) != 0)
        return false;

    _mm_storeu_ps(reinterpret_cast<float *>(rdram + out + 8u), turn);
    // One number at a time: _mm_storel_epi64 becomes a store that needs an address divisible by 8 on the Vita (data abort),
    // and the game's frames are only on multiples of 4. Vita3K does not check this.
    _mm_store_ss(reinterpret_cast<float *>(rdram + out + 24u), place);
    _mm_store_ss(reinterpret_cast<float *>(rdram + out + 28u), _mm_shuffle_ps(place, place, _MM_SHUFFLE(1, 1, 1, 1)));
    _mm_store_ss(reinterpret_cast<float *>(rdram + out + 32u), _mm_movehl_ps(place, place));
    ++g_native;
    return true;
}

bool install(PS2Runtime &runtime, bool enabled)
{
    if (!enabled)
        return false;
    if (!runtime.hasFunction(kInterpolateAddress))
    {
        ++g_installFailures;
        return false;
    }
    const GuestFunction current = runtime.lookupFunction(kInterpolateAddress);
    if (!current)
    {
        ++g_installFailures;
        return false;
    }
    if (current == &originalHook)
        return g_originals.find(kInterpolateAddress) != g_originals.end();
    g_originals[kInterpolateAddress] = current;
    if (!runtime.replaceFunction(kInterpolateAddress, &originalHook))
    {
        ++g_installFailures;
        return false;
    }
    return true;
}

Counters counters()
{
    return {g_native, g_guestFallbacks, g_installFailures};
}

void reset()
{
    g_native = g_guestFallbacks = g_installFailures = 0u;
}

void resetCounters() { reset(); }

void logCounters()
{
    std::fprintf(stderr, "[p3fes-native-hanim] native=%llu guestFallbacks=%llu installFailures=%llu\n",
                 static_cast<unsigned long long>(g_native),
                 static_cast<unsigned long long>(g_guestFallbacks),
                 static_cast<unsigned long long>(g_installFailures));
}
}
