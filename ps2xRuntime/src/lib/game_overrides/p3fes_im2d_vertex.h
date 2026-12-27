#pragma once

#if defined(USE_SSE2NEON)
#include "sse2neon.h"
#else
#include <immintrin.h>
#endif

#include <cstdint>
#include <cstring>

namespace p3fes_im2d
{
// Neither infinite nor "not a number", told from the bits: a compare in the float unit makes the Vita's processor wait.
inline bool finiteBits(const float *value)
{
    uint32_t bits;
    std::memcpy(&bits, value, 4u);
    return (bits & 0x7F800000u) != 0x7F800000u;
}

// A RenderWare screen vertex (x, y, z at 0, u, v at 16, r, g, b, a as floats from 0 to 255 at 32). Texture coordinates that
// are not finite become 0. Colours are clamped and rounded, halves up; one that is not finite becomes 0.
inline void readVertex(const uint8_t *in, float *xyz, float *uv, uint8_t *color)
{
    std::memcpy(xyz, in, 12u);
    std::memcpy(uv, in + 16u, 8u);
    for (int i = 0; i < 2; ++i)
        if (!finiteBits(uv + i))
            uv[i] = 0.0f;
    const __m128 raw = _mm_loadu_ps(reinterpret_cast<const float *>(in + 32u));
    const __m128i exponent = _mm_set1_epi32(0x7F800000);
    const __m128i odd = _mm_cmpeq_epi32(_mm_and_si128(_mm_castps_si128(raw), exponent), exponent);
    const __m128 value = _mm_min_ps(_mm_max_ps(_mm_castsi128_ps(_mm_andnot_si128(odd, _mm_castps_si128(raw))), _mm_setzero_ps()), _mm_set1_ps(255.0f));
    const __m128i whole = _mm_cvttps_epi32(value);
    const __m128i up = _mm_castps_si128(_mm_cmpge_ps(_mm_sub_ps(value, _mm_cvtepi32_ps(whole)), _mm_set1_ps(0.5f)));
    __m128i bytes = _mm_sub_epi32(whole, up); // true is -1
    bytes = _mm_packs_epi32(bytes, bytes);
    bytes = _mm_packus_epi16(bytes, bytes);
    float packed; // stays in the float unit on its way to memory
    _mm_store_ss(&packed, _mm_castsi128_ps(bytes));
    std::memcpy(color, &packed, 4u);
}
}
