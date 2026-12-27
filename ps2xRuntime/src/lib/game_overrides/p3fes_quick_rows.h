#pragma once

#include <cstdint>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#else
#include <smmintrin.h>
#endif

// Four floats, and products of matrices that stay in the vector unit from the first load to the last store: on the Vita every way
// between the vector unit and the integer unit, or back through memory, costs as much as a whole product. Rows are x, y, z and a
// fourth lane that the products leave undefined.
namespace p3fes_quick_rows
{
#if defined(__ARM_NEON)
using V = float32x4_t;
using I = uint32x4_t;
inline V load(const void *p) { return vreinterpretq_f32_u8(vld1q_u8(static_cast<const uint8_t *>(p))); }
inline void store(void *p, V v) { vst1q_u8(static_cast<uint8_t *>(p), vreinterpretq_u8_f32(v)); }
inline I bits(uint32_t v) { return vdupq_n_u32(v); }
inline I absolute(V v) { return vandq_u32(vreinterpretq_u32_f32(v), vdupq_n_u32(0x7fffffffu)); }
inline I both(I a, I b) { return vandq_u32(a, b); }
inline I either(I a, I b) { return vorrq_u32(a, b); }
inline I highest(I a, I b) { return vmaxq_u32(a, b); }
inline I zero(I a) { return vceqq_u32(a, vdupq_n_u32(0u)); }
inline I within(I a, uint32_t from, uint32_t span) { return vcleq_u32(vsubq_u32(a, vdupq_n_u32(from)), vdupq_n_u32(span)); }
inline bool allSet(I a)
{
    const uint32x2_t v = vand_u32(vget_low_u32(a), vget_high_u32(a));
    return (vget_lane_u32(v, 0) & vget_lane_u32(v, 1)) == 0xffffffffu;
}
inline I lanes(uint32_t x, uint32_t y, uint32_t z, uint32_t w) { const uint32_t v[4] = {x, y, z, w}; return vld1q_u32(v); }
inline V pick(I mask, V yes, V no) { return vbslq_f32(mask, yes, no); }
// x, y, z of a row times the first three rows of b
inline V turn(V a, const V *b)
{
    const float32x2_t xy = vget_low_f32(a), zw = vget_high_f32(a);
    return vaddq_f32(vaddq_f32(vmulq_lane_f32(b[0], xy, 0), vmulq_lane_f32(b[1], xy, 1)), vmulq_lane_f32(b[2], zw, 0));
}
inline V sum(V a, V b) { return vaddq_f32(a, b); }
// The rotation of a quaternion, the same operations as in apply()
inline void rotation(V q, V *row)
{
    const float32x2_t xy = vget_low_f32(q), zw = vget_high_f32(q);
    const V yzxx = vcombine_f32(vext_f32(xy, zw, 1), vdup_lane_f32(xy, 0));            // y z x x
    const V zxyy = vcombine_f32(vset_lane_f32(vget_lane_f32(xy, 0), zw, 1), vdup_lane_f32(xy, 1)); // z x y y
    const V two = vdupq_n_f32(2.0f);
    const V p = vmulq_f32(q, yzxx);                                                  // xy yz zx
    const V w = vmulq_lane_f32(zxyy, zw, 1);                                          // wz wx wy
    const V plus = vmulq_f32(two, vaddq_f32(p, w)), minus = vmulq_f32(two, vsubq_f32(p, w));
    const V square = vmulq_f32(yzxx, yzxx), other = vmulq_f32(zxyy, zxyy);             // yy zz xx, zz xx yy
    const V diagonal = vsubq_f32(vdupq_n_f32(1.0f), vmulq_f32(two, vaddq_f32(square, other)));
    // row 0: d0 plus0 minus2, row 1: minus0 d1 plus1, row 2: plus2 minus1 d2
    row[0] = vcombine_f32(vzip_f32(vget_low_f32(diagonal), vget_low_f32(plus)).val[0], vget_high_f32(minus));
    const float32x2x2_t middle = vtrn_f32(vget_low_f32(diagonal), vget_low_f32(plus)); // d0 plus0, d1 plus1
    row[1] = vcombine_f32(vset_lane_f32(vget_lane_f32(middle.val[1], 0), vget_low_f32(minus), 1), vdup_lane_f32(vget_low_f32(plus), 1));
    row[2] = vcombine_f32(vset_lane_f32(vget_lane_f32(vget_high_f32(plus), 0), vget_low_f32(minus), 0), vget_high_f32(diagonal));
}
inline V moved(const void *key20) { return vextq_f32(load(key20), vdupq_n_f32(0.0f), 1); } // w x y z at +20: x y z 0
#else
using V = __m128;
using I = __m128i;
inline V load(const void *p) { return _mm_castsi128_ps(_mm_loadu_si128(static_cast<const __m128i *>(p))); }
inline void store(void *p, V v) { _mm_storeu_si128(static_cast<__m128i *>(p), _mm_castps_si128(v)); }
inline I bits(uint32_t v) { return _mm_set1_epi32(static_cast<int>(v)); }
inline I absolute(V v) { return _mm_and_si128(_mm_castps_si128(v), bits(0x7fffffffu)); }
inline I both(I a, I b) { return _mm_and_si128(a, b); }
inline I either(I a, I b) { return _mm_or_si128(a, b); }
inline I highest(I a, I b) { return _mm_max_epu32(a, b); }
inline I zero(I a) { return _mm_cmpeq_epi32(a, _mm_setzero_si128()); }
inline I within(I a, uint32_t from, uint32_t span)
{
    const I v = _mm_sub_epi32(a, bits(from));
    return _mm_cmpeq_epi32(_mm_max_epu32(v, bits(span)), bits(span));
}
inline bool allSet(I a) { return _mm_movemask_epi8(a) == 0xffff; }
inline I lanes(uint32_t x, uint32_t y, uint32_t z, uint32_t w) { return _mm_setr_epi32(static_cast<int>(x), static_cast<int>(y), static_cast<int>(z), static_cast<int>(w)); }
inline V pick(I mask, V yes, V no) { return _mm_blendv_ps(no, yes, _mm_castsi128_ps(mask)); }
inline V turn(V a, const V *b)
{
    return _mm_add_ps(_mm_add_ps(_mm_mul_ps(b[0], _mm_shuffle_ps(a, a, 0x00)), _mm_mul_ps(b[1], _mm_shuffle_ps(a, a, 0x55))), _mm_mul_ps(b[2], _mm_shuffle_ps(a, a, 0xaa)));
}
inline V sum(V a, V b) { return _mm_add_ps(a, b); }
inline void rotation(V q, V *row)
{
    const V yzx = _mm_shuffle_ps(q, q, _MM_SHUFFLE(0, 0, 2, 1)), zxy = _mm_shuffle_ps(q, q, _MM_SHUFFLE(1, 1, 0, 2)), two = _mm_set1_ps(2.0f);
    const V p = _mm_mul_ps(q, yzx), w = _mm_mul_ps(zxy, _mm_shuffle_ps(q, q, 0xff));
    alignas(16) float plus[4], minus[4], d[4];
    _mm_store_ps(plus, _mm_mul_ps(two, _mm_add_ps(p, w)));
    _mm_store_ps(minus, _mm_mul_ps(two, _mm_sub_ps(p, w)));
    _mm_store_ps(d, _mm_sub_ps(_mm_set1_ps(1.0f), _mm_mul_ps(two, _mm_add_ps(_mm_mul_ps(yzx, yzx), _mm_mul_ps(zxy, zxy)))));
    row[0] = _mm_setr_ps(d[0], plus[0], minus[2], 0.0f);
    row[1] = _mm_setr_ps(minus[0], d[1], plus[1], 0.0f);
    row[2] = _mm_setr_ps(plus[2], minus[1], d[2], 0.0f);
}
inline V moved(const void *key20) { return _mm_castsi128_ps(_mm_srli_si128(_mm_castps_si128(load(key20)), 4)); }
#endif
inline void product(const V *a, const V *b, V *out)
{
    out[0] = turn(a[0], b);
    out[1] = turn(a[1], b);
    out[2] = turn(a[2], b);
    out[3] = sum(turn(a[3], b), b[3]);
}
inline I size(I most, const V *rows)
{
    return highest(most, highest(highest(absolute(rows[0]), absolute(rows[1])), highest(absolute(rows[2]), absolute(rows[3]))));
}
}
