// The few NEON operations src/gx and src/spu use. On the desktop the same names over plain arrays, so that the code the Vita runs
// is the code checked against melonDS there.
#pragma once

#if defined(__ARM_NEON)
#include <arm_neon.h>
#else
#include <cstdint>

struct int32x2_t {
    int32_t v[2];
};
struct int32x4_t {
    int32_t v[4];
};
struct int64x2_t {
    int64_t v[2];
};
inline int32x4_t vld1q_s32(const int32_t* p) { return {{p[0], p[1], p[2], p[3]}}; }
inline void vst1q_s32(int32_t* p, int32x4_t a) {
    for (int i = 0; i < 4; i++) p[i] = a.v[i];
}
struct int16x4_t {
    int16_t v[4];
};
inline int16x4_t vld1_s16(const int16_t* p) { return {{p[0], p[1], p[2], p[3]}}; }
inline int32x4_t vmovl_s16(int16x4_t a) { return {{a.v[0], a.v[1], a.v[2], a.v[3]}}; }
inline int32x4_t vmlaq_n_s32(int32x4_t s, int32x4_t a, int32_t b) {
    for (int i = 0; i < 4; i++) s.v[i] = int32_t(uint32_t(s.v[i]) + uint32_t(a.v[i]) * uint32_t(b));
    return s;
}
inline int32x2_t vget_low_s32(int32x4_t a) { return {{a.v[0], a.v[1]}}; }
inline int32x2_t vget_high_s32(int32x4_t a) { return {{a.v[2], a.v[3]}}; }
inline int32x4_t vcombine_s32(int32x2_t a, int32x2_t b) { return {{a.v[0], a.v[1], b.v[0], b.v[1]}}; }
inline int32x4_t vaddq_s32(int32x4_t a, int32x4_t b) {
    for (int i = 0; i < 4; i++) a.v[i] = int32_t(uint32_t(a.v[i]) + uint32_t(b.v[i]));
    return a;
}
inline int64x2_t vmull_n_s32(int32x2_t a, int32_t b) { return {{int64_t(a.v[0]) * b, int64_t(a.v[1]) * b}}; }
inline int64x2_t vmlal_n_s32(int64x2_t s, int32x2_t a, int32_t b) {
    for (int i = 0; i < 2; i++) s.v[i] = int64_t(uint64_t(s.v[i]) + uint64_t(int64_t(a.v[i]) * b));
    return s;
}
// (shifts by a constant: the intrinsics want one)
inline int64x2_t vaddq_s64(int64x2_t a, int64x2_t b) {
    for (int i = 0; i < 2; i++) a.v[i] = int64_t(uint64_t(a.v[i]) + uint64_t(b.v[i]));
    return a;
}
inline int64x2_t vshll_n_s32(int32x2_t a, int n) { return {{int64_t(a.v[0]) * (int64_t(1) << n), int64_t(a.v[1]) * (int64_t(1) << n)}}; }
inline int32x2_t vshrn_n_s64(int64x2_t a, int n) { return {{int32_t(a.v[0] >> n), int32_t(a.v[1] >> n)}}; }
#endif
