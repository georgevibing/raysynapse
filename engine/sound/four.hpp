#pragma once
// Four numbers at once, for the loops that take most of the time of a mix. Every platform does the same steps
// in the same order and rounds each number the same way.

#include <cstdint>

#if defined(__wasm_simd128__)
#include <wasm_simd128.h>
#elif defined(__ARM_NEON)
#include <arm_neon.h>
#elif defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#else
#include <cstring>
#endif

namespace engine::sound {
struct Four {
#if defined(__wasm_simd128__)
    v128_t v;
    Four(v128_t x) : v(x) {}
    Four(float x) : v(wasm_f32x4_splat(x)) {}
    static Four load(const float* p) { return wasm_v128_load(p); }
    void store(float* p) const { wasm_v128_store(p, v); }
    friend Four operator+(Four a, Four b) { return wasm_f32x4_add(a.v, b.v); }
    friend Four operator*(Four a, Four b) { return wasm_f32x4_mul(a.v, b.v); }
    // Four 16-bit samples, and one channel of four stereo ones.
    static Four samples(const std::int16_t* p) { return wasm_f32x4_convert_i32x4(wasm_i32x4_load16x4(p)); }
    static Four left(const std::int16_t* p) { return wasm_f32x4_convert_i32x4(wasm_i32x4_shr(wasm_i32x4_shl(wasm_v128_load(p), 16), 16)); }
    static Four right(const std::int16_t* p) { return wasm_f32x4_convert_i32x4(wasm_i32x4_shr(wasm_v128_load(p), 16)); }
#elif defined(__ARM_NEON)
    float32x4_t v;
    Four(float32x4_t x) : v(x) {}
    Four(float x) : v(vdupq_n_f32(x)) {}
    static Four load(const float* p) { return vld1q_f32(p); }
    void store(float* p) const { vst1q_f32(p, v); }
    friend Four operator+(Four a, Four b) { return vaddq_f32(a.v, b.v); }
    friend Four operator*(Four a, Four b) { return vmulq_f32(a.v, b.v); }
    static Four samples(const std::int16_t* p) { return vcvtq_f32_s32(vmovl_s16(vld1_s16(p))); }
    static Four left(const std::int16_t* p) { return vcvtq_f32_s32(vmovl_s16(vld2_s16(p).val[0])); }
    static Four right(const std::int16_t* p) { return vcvtq_f32_s32(vmovl_s16(vld2_s16(p).val[1])); }
#elif defined(__SSE2__) || defined(_M_X64)
    __m128 v;
    Four(__m128 x) : v(x) {}
    Four(float x) : v(_mm_set1_ps(x)) {}
    static Four load(const float* p) { return _mm_loadu_ps(p); }
    void store(float* p) const { _mm_storeu_ps(p, v); }
    friend Four operator+(Four a, Four b) { return _mm_add_ps(a.v, b.v); }
    friend Four operator*(Four a, Four b) { return _mm_mul_ps(a.v, b.v); }
    static Four samples(const std::int16_t* p) {
        const auto x = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(p));
        return _mm_cvtepi32_ps(_mm_srai_epi32(_mm_unpacklo_epi16(x, x), 16));
    }
    static Four left(const std::int16_t* p) {
        return _mm_cvtepi32_ps(_mm_srai_epi32(_mm_slli_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p)), 16), 16));
    }
    static Four right(const std::int16_t* p) {
        return _mm_cvtepi32_ps(_mm_srai_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p)), 16));
    }
#else
    float v[4];
    Four(float x) : v{x, x, x, x} {}
    Four(float a, float b, float c, float d) : v{a, b, c, d} {}
    static Four load(const float* p) { return {p[0], p[1], p[2], p[3]}; }
    void store(float* p) const { std::memcpy(p, v, sizeof v); }
    friend Four operator+(Four a, Four b) { return {a.v[0] + b.v[0], a.v[1] + b.v[1], a.v[2] + b.v[2], a.v[3] + b.v[3]}; }
    friend Four operator*(Four a, Four b) { return {a.v[0] * b.v[0], a.v[1] * b.v[1], a.v[2] * b.v[2], a.v[3] * b.v[3]}; }
    static Four samples(const std::int16_t* p) { return {float(p[0]), float(p[1]), float(p[2]), float(p[3])}; }
    static Four left(const std::int16_t* p) { return {float(p[0]), float(p[2]), float(p[4]), float(p[6])}; }
    static Four right(const std::int16_t* p) { return {float(p[1]), float(p[3]), float(p[5]), float(p[7])}; }
#endif
    [[nodiscard]] float sum() const {
        float x[4];
        store(x);
        return (x[0] + x[1]) + (x[2] + x[3]);
    }
};
} // namespace engine::sound
