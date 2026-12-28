/*
 * Small 3D math library. See clean_math.h for what each function does.
 *
 * Written from the descriptions in docs/clean/, by an author who has not seen
 * the game's code or its converted form.
 *
 * The NEON versions are aimed at the Cortex-A9. Two facts shape them:
 *  - moving a result from NEON to a core register stalls for many cycles, so
 *    each function does it once, at the end, instead of testing as it goes;
 *    float comparisons are read from the sign of a difference, since compilers
 *    may otherwise carry the operands out one by one;
 *  - data is usually not cached, so sequential inputs are prefetched and
 *    nothing is read that is not needed.
 */
#include "clean_math.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#if defined(__ARM_NEON) && !defined(CLEAN_MATH_PLAIN_C)
#define USE_NEON 1
#include <arm_neon.h>
#else
#define USE_NEON 0
#endif

/* Always inlined: a call would pass vectors through core registers. */
#if defined(__GNUC__)
#define INLINE static inline __attribute__((always_inline))
#else
#define INLINE static inline
#endif

#if defined(__GNUC__)
/* The address is computed as an integer: it may lie past the end of an array. */
#define PREFETCH(p, bytes) __builtin_prefetch((const void *)((uintptr_t)(p) + (bytes)))
#else
#define PREFETCH(p, bytes) ((void)0)
#endif

/* Allowance for rounding in the sphere tests, relative to the sizes involved.
 * It covers the four-term sum, the comparison and normals whose length is 1
 * only to float precision, so that a sphere is never wrongly put outside. */
#define SPHERE_SLACK 0x1p-20f

/* ---- helpers ----------------------------------------------------------- */

/* A float is finite when its exponent bits are not all ones. Dropping the sign
 * makes that an integer comparison, so many values can share one test: keep the
 * largest and compare once. */
#define NOT_FINITE 0xff000000u

#if USE_NEON

INLINE uint32x4_t magnitude(float32x4_t v)
{
    return vshlq_n_u32(vreinterpretq_u32_f32(v), 1);
}

INLINE int all_finite(uint32x4_t largest)
{
    uint32x2_t m = vpmax_u32(vget_low_u32(largest), vget_high_u32(largest));
    m = vpmax_u32(m, m);
    return vget_lane_u32(m, 0) < NOT_FINITE;
}

INLINE float32x4_t load3(const float p[3])
{
    return vcombine_f32(vld1_f32(p), vld1_dup_f32(p + 2));
}

INLINE void store3(float p[3], float32x4_t v)
{
    vst1_f32(p, vget_low_f32(v));
    vst1q_lane_f32(p + 2, v, 2);
}

/* v * (r0, r1, r2, r3) as a row vector times a matrix. */
INLINE float32x4_t row_times(float32x4_t v, float32x4_t r0, float32x4_t r1,
                                    float32x4_t r2, float32x4_t r3)
{
    float32x4_t s = vmulq_lane_f32(r0, vget_low_f32(v), 0);
    s = vmlaq_lane_f32(s, r1, vget_low_f32(v), 1);
    s = vmlaq_lane_f32(s, r2, vget_high_f32(v), 0);
    return vmlaq_lane_f32(s, r3, vget_high_f32(v), 1);
}

/* Turns four rows of four into four columns of four. */
INLINE float32x4x4_t transpose(float32x4_t a, float32x4_t b,
                                      float32x4_t c, float32x4_t d)
{
    float32x4x2_t ab = vtrnq_f32(a, b);
    float32x4x2_t cd = vtrnq_f32(c, d);
    float32x4x4_t t;
    t.val[0] = vcombine_f32(vget_low_f32(ab.val[0]), vget_low_f32(cd.val[0]));
    t.val[1] = vcombine_f32(vget_low_f32(ab.val[1]), vget_low_f32(cd.val[1]));
    t.val[2] = vcombine_f32(vget_high_f32(ab.val[0]), vget_high_f32(cd.val[0]));
    t.val[3] = vcombine_f32(vget_high_f32(ab.val[1]), vget_high_f32(cd.val[1]));
    return t;
}

/* Square roots of both lanes, neither negative, and v[0] / v[1] in lane 0.
 * NEON has only estimates of these, so on 32-bit ARM the VFP instructions work
 * directly on the halves of a D register: going through float variables makes
 * the compiler move the values to core registers and back. */
INLINE float32x2_t roots(float32x2_t v)
{
#if defined(__arm__)
    register float32x2_t d __asm__("d7") = v;
    __asm__("vsqrt.f32 s14, s14\n\tvsqrt.f32 s15, s15" : "+w"(d));
    return d;
#else
    return vsqrt_f32(v);
#endif
}

INLINE float32x2_t first_root(float32x2_t v)
{
#if defined(__arm__)
    register float32x2_t d __asm__("d7") = v;
    __asm__("vsqrt.f32 s14, s14" : "+w"(d));
    return d;
#else
    return vsqrt_f32(v);
#endif
}

INLINE float32x2_t quotient(float32x2_t v)
{
#if defined(__arm__)
    register float32x2_t d __asm__("d7") = v;
    __asm__("vdiv.f32 s14, s14, s15" : "+w"(d));
    return d;
#else
    return vdiv_f32(v, vdup_lane_f32(v, 1));
#endif
}

/* -1 where v is above 0, else 0; -0 is not above 0. */
INLINE int32x2_t if_positive(float32x2_t v)
{
    return vreinterpret_s32_u32(vcgt_s32(vreinterpret_s32_f32(v), vdup_n_s32(0)));
}

/* How far to go from one value to another: the fraction, in lane 0. */
typedef float32x2_t Way;
#define WAY(u) vdup_n_f32(u)

#else

INLINE uint32_t magnitude(float v)
{
    uint32_t bits;
    memcpy(&bits, &v, sizeof bits);
    return bits << 1;
}

INLINE uint32_t larger(uint32_t a, uint32_t b)
{
    return a > b ? a : b;
}

INLINE uint32_t largest_of(const float *v, int n, uint32_t largest)
{
    for (int i = 0; i < n; i++)
        largest = larger(largest, magnitude(v[i]));
    return largest;
}

typedef float Way;
#define WAY(u) (u)

/* out = x * y, rows of x times matrix y. out must be neither. */
INLINE void multiply(float *restrict out, const float *restrict x,
                            const float *restrict y)
{
    for (int i = 0; i < 16; i += 4)
        for (int j = 0; j < 4; j++)
            out[i + j] = x[i] * y[j] + x[i + 1] * y[4 + j] +
                         x[i + 2] * y[8 + j] + x[i + 3] * y[12 + j];
}

#endif

/* ---- 01: matrices and visibility ---------------------------------------- */

int clean_matrix_product(float out[16], const float a[16], const float b[16])
{
#if USE_NEON
    float32x4_t a0 = vld1q_f32(a), a1 = vld1q_f32(a + 4);
    float32x4_t a2 = vld1q_f32(a + 8), a3 = vld1q_f32(a + 12);
    float32x4_t b0 = vld1q_f32(b), b1 = vld1q_f32(b + 4);
    float32x4_t b2 = vld1q_f32(b + 8), b3 = vld1q_f32(b + 12);
    float32x4_t r0 = row_times(b0, a0, a1, a2, a3);
    float32x4_t r1 = row_times(b1, a0, a1, a2, a3);
    float32x4_t r2 = row_times(b2, a0, a1, a2, a3);
    float32x4_t r3 = row_times(b3, a0, a1, a2, a3);
    vst1q_f32(out, r0);
    vst1q_f32(out + 4, r1);
    vst1q_f32(out + 8, r2);
    vst1q_f32(out + 12, r3);
    return all_finite(vmaxq_u32(vmaxq_u32(magnitude(r0), magnitude(r1)),
                                vmaxq_u32(magnitude(r2), magnitude(r3))));
#else
    float r[16];
    multiply(r, b, a);
    memcpy(out, r, sizeof r);
    return largest_of(r, 16, 0) < NOT_FINITE;
#endif
}

int clean_point_transform(float out[3], const float m[16], const float p[3])
{
#if USE_NEON
    float32x2_t xy = vld1_f32(p), z = vld1_dup_f32(p + 2);
    float32x4_t s = vmlaq_lane_f32(vld1q_f32(m + 12), vld1q_f32(m), xy, 0);
    s = vmlaq_lane_f32(s, vld1q_f32(m + 4), xy, 1);
    s = vmlaq_lane_f32(s, vld1q_f32(m + 8), z, 0);
    store3(out, s);
    /* The fourth coordinate is not asked for, so it must not affect the answer. */
    uint32x4_t size = magnitude(s);
    uint32x2_t top = vdup_lane_u32(vget_high_u32(size), 0);
    return all_finite(vcombine_u32(vget_low_u32(size), top));
#else
    float x = p[0], y = p[1], z = p[2], r[3];
    for (int j = 0; j < 3; j++)
        r[j] = x * m[j] + y * m[4 + j] + z * m[8 + j] + m[12 + j];
    memcpy(out, r, sizeof r);
    return largest_of(r, 3, 0) < NOT_FINITE;
#endif
}

int clean_sphere_in_view(const CleanView *v, const float centre[3], float radius)
{
    /* All the distances are compared with one limit: the radius plus a slack
     * that bounds the rounding error for any normal of length 1. */
#if USE_NEON
    float32x2_t xy = vld1_f32(centre), z = vld1_dup_f32(centre + 2);
    float32x4x2_t side = vld2q_f32(&v->side[0][0]);
    float32x2_t depth = vld1_f32(&v->near_z);
    float32x2_t r = vdup_n_f32(radius);

    float32x4_t xxyy = vcombine_f32(vdup_lane_f32(xy, 0), vdup_lane_f32(xy, 1));
    float32x4_t d = vmulq_f32(side.val[0], xxyy);
    d = vmlaq_lane_f32(d, side.val[1], z, 0);

    /* (near - z, far - z) to (near - z, z - far) by flipping one sign. */
    float32x2_t ends = vsub_f32(depth, z);
    ends = vreinterpret_f32_u32(veor_u32(vreinterpret_u32_f32(ends),
                                         vcreate_u32(0x8000000000000000u)));

    float32x2_t most = vmax_f32(vmax_f32(vget_low_f32(d), vget_high_f32(d)), ends);
    most = vpmax_f32(most, most);

    float32x2_t size = vabs_f32(xy);
    size = vadd_f32(vpadd_f32(size, size), vadd_f32(vabs_f32(z), r));
    float32x2_t limit = vmla_n_f32(r, size, SPHERE_SLACK);
    return vget_lane_s32(vreinterpret_s32_f32(vsub_f32(limit, most)), 0) >= 0;
#else
    float x = centre[0], y = centre[1], z = centre[2];
    float limit = radius + SPHERE_SLACK * (fabsf(x) + fabsf(y) + fabsf(z) + radius);
    if (v->near_z - z > limit || z - v->far_z > limit)
        return 0;
    for (int k = 0; k < 4; k++)
        if (v->side[k][0] * (k < 2 ? x : y) + v->side[k][1] * z > limit)
            return 0;
    return 1;
#endif
}

#if USE_NEON
/* Loads four planes as columns (x, y, z, d), repeating the last when there are
 * fewer than four: repeating a plane does not change either answer. */
INLINE float32x4x4_t few_planes(const float (*plane)[4], int planes)
{
    return transpose(vld1q_f32(plane[0]), vld1q_f32(plane[planes > 1 ? 1 : 0]),
                     vld1q_f32(plane[planes - 1]), vld1q_f32(plane[planes - 1]));
}
#endif

int clean_box_inside_convex(const float min[3], const float max[3],
                            const float (*plane)[4], int planes)
{
    /* For each plane, only the corner furthest along the normal matters: take
     * max where the normal's component is positive and min where negative. */
#if USE_NEON
    if (planes <= 0)
        return 1;
    float32x4_t x0 = vld1q_dup_f32(min), x1 = vld1q_dup_f32(max);
    float32x4_t y0 = vld1q_dup_f32(min + 1), y1 = vld1q_dup_f32(max + 1);
    float32x4_t z0 = vld1q_dup_f32(min + 2), z1 = vld1q_dup_f32(max + 2);
    /* As integers, positive floats are above 0 and all others are not. */
    int32x4_t most = vdupq_n_s32(0);
    int i = 0;
    for (;;) {
        /* The last group of four may repeat planes of the one before. */
        float32x4x4_t p = planes >= 4 ? vld4q_f32(plane[i]) : few_planes(plane, planes);
        uint32x4_t nx = vreinterpretq_u32_s32(vshrq_n_s32(vreinterpretq_s32_f32(p.val[0]), 31));
        uint32x4_t ny = vreinterpretq_u32_s32(vshrq_n_s32(vreinterpretq_s32_f32(p.val[1]), 31));
        uint32x4_t nz = vreinterpretq_u32_s32(vshrq_n_s32(vreinterpretq_s32_f32(p.val[2]), 31));
        float32x4_t s = vmlaq_f32(p.val[3], p.val[0], vbslq_f32(nx, x0, x1));
        s = vmlaq_f32(s, p.val[1], vbslq_f32(ny, y0, y1));
        s = vmlaq_f32(s, p.val[2], vbslq_f32(nz, z0, z1));
        most = vmaxq_s32(most, vreinterpretq_s32_f32(s));
        if (i + 4 >= planes)
            break;
        i = i + 8 <= planes ? i + 4 : planes - 4;
    }
    int32x2_t any = vpmax_s32(vget_low_s32(most), vget_high_s32(most));
    any = vpmax_s32(any, any);
    return vget_lane_s32(any, 0) == 0;
#else
    for (int i = 0; i < planes; i++) {
        const float *n = plane[i];
        float s = n[3] + n[0] * (n[0] < 0.0f ? min[0] : max[0]) +
                  n[1] * (n[1] < 0.0f ? min[1] : max[1]) +
                  n[2] * (n[2] < 0.0f ? min[2] : max[2]);
        if (s > 0.0f)
            return 0;
    }
    return 1;
#endif
}

int clean_sphere_inside_convex(const float centre[3], float radius,
                               const float (*plane)[4], int planes)
{
    /* Only the largest signed distance matters. The slack may leave out the
     * plane's own offset: when the comparison is close, the offset is no larger
     * than the radius plus the size of the centre. */
#if USE_NEON
    if (planes <= 0)
        return 2;
    float32x4_t x = vld1q_dup_f32(centre), y = vld1q_dup_f32(centre + 1);
    float32x4_t z = vld1q_dup_f32(centre + 2);
    float32x4_t most4 = vdupq_n_f32(-HUGE_VALF);
    float32x2_t r = vdup_n_f32(radius);
    int i = 0;
    for (;;) {
        float32x4x4_t p = planes >= 4 ? vld4q_f32(plane[i]) : few_planes(plane, planes);
        float32x4_t s = vmlaq_f32(p.val[3], p.val[0], x);
        s = vmlaq_f32(s, p.val[1], y);
        s = vmlaq_f32(s, p.val[2], z);
        most4 = vmaxq_f32(most4, s);
        if (i + 4 >= planes)
            break;
        i = i + 8 <= planes ? i + 4 : planes - 4;
    }
    float32x2_t most = vpmax_f32(vget_low_f32(most4), vget_high_f32(most4));
    most = vpmax_f32(most, most);

    float32x2_t size = vadd_f32(vabs_f32(vget_low_f32(x)), vabs_f32(vget_low_f32(y)));
    size = vadd_f32(size, vadd_f32(vabs_f32(vget_low_f32(z)), r));
    float32x2_t limit = vmla_n_f32(r, size, SPHERE_SLACK);

    /* One less for not being inside, and one less again for being outside. */
    int32x2_t not_in = if_positive(vadd_f32(most, r));
    int32x2_t out = if_positive(vsub_f32(most, limit));
    return vget_lane_s32(vadd_s32(vadd_s32(vdup_n_s32(2), not_in), out), 0);
#else
    float x = centre[0], y = centre[1], z = centre[2];
    float limit = radius + SPHERE_SLACK * (fabsf(x) + fabsf(y) + fabsf(z) + radius);
    int answer = 2;
    for (int i = 0; i < planes; i++) {
        float s = plane[i][0] * x + plane[i][1] * y + plane[i][2] * z + plane[i][3];
        if (s > limit)
            return 0;
        if (s > -radius)
            answer = 1;
    }
    return answer;
#endif
}

/* ---- 02: skeleton ------------------------------------------------------- */

int clean_skeleton(float (*out)[16], const float (*own)[16],
                   const uint16_t *parent, int bones, const float *place)
{
#if USE_NEON
    if (bones <= 0)
        return 1;
    /* (w0..w3) is always the world matrix of the bone just finished. Most bones
     * follow their parent directly, and then nothing has to be reloaded. */
    float32x4_t w0 = vld1q_f32(own[0]), w1 = vld1q_f32(own[0] + 4);
    float32x4_t w2 = vld1q_f32(own[0] + 8), w3 = vld1q_f32(own[0] + 12);
    uint32x4_t largest = vdupq_n_u32(0);
    int k = 0;
    if (place) {
        float32x4_t p0 = vld1q_f32(place), p1 = vld1q_f32(place + 4);
        float32x4_t p2 = vld1q_f32(place + 8), p3 = vld1q_f32(place + 12);
        w0 = row_times(w0, p0, p1, p2, p3);
        w1 = row_times(w1, p0, p1, p2, p3);
        w2 = row_times(w2, p0, p1, p2, p3);
        w3 = row_times(w3, p0, p1, p2, p3);
    }
    for (;;) {
        vst1q_f32(out[k], w0);
        vst1q_f32(out[k] + 4, w1);
        vst1q_f32(out[k] + 8, w2);
        vst1q_f32(out[k] + 12, w3);
        largest = vmaxq_u32(largest, magnitude(w0));
        largest = vmaxq_u32(largest, magnitude(w1));
        largest = vmaxq_u32(largest, magnitude(w2));
        largest = vmaxq_u32(largest, magnitude(w3));
        if (++k >= bones)
            break;
        PREFETCH(own[k], 128);
        PREFETCH(own[k], 160);
        PREFETCH(out[k], 128);
        PREFETCH(out[k], 160);
        int up = parent[k];
        if (up != k - 1) {
            w0 = vld1q_f32(out[up]);
            w1 = vld1q_f32(out[up] + 4);
            w2 = vld1q_f32(out[up] + 8);
            w3 = vld1q_f32(out[up] + 12);
        }
        float32x4_t n0 = row_times(vld1q_f32(own[k]), w0, w1, w2, w3);
        float32x4_t n1 = row_times(vld1q_f32(own[k] + 4), w0, w1, w2, w3);
        float32x4_t n2 = row_times(vld1q_f32(own[k] + 8), w0, w1, w2, w3);
        float32x4_t n3 = row_times(vld1q_f32(own[k] + 12), w0, w1, w2, w3);
        w0 = n0;
        w1 = n1;
        w2 = n2;
        w3 = n3;
    }
    return all_finite(largest);
#else
    uint32_t largest = 0;
    for (int k = 0; k < bones; k++) {
        const float *up = k ? out[parent[k]] : place;
        if (up)
            multiply(out[k], own[k], up);
        else
            memcpy(out[k], own[k], sizeof out[k]);
        largest = largest_of(out[k], 16, largest);
    }
    return largest < NOT_FINITE;
#endif
}

#if USE_NEON
/* Four rotations at once, as columns; the places written may repeat. */
INLINE void turns4(float32x4x4_t q, float *m0, float *m1, float *m2, float *m3)
{
    float32x4_t x = q.val[0], y = q.val[1], z = q.val[2], w = q.val[3];
    float32x4_t one = vdupq_n_f32(1.0f), zero = vdupq_n_f32(0.0f);
    float32x4_t x2 = vaddq_f32(x, x), y2 = vaddq_f32(y, y), z2 = vaddq_f32(z, z);
    float32x4_t xy = vmulq_f32(x, y2), xz = vmulq_f32(x, z2), yz = vmulq_f32(y, z2);
    float32x4_t no_x = vmlsq_f32(one, x, x2);
    float32x4_t yy = vmulq_f32(y, y2), zz = vmulq_f32(z, z2);

    float32x4x4_t r0 = transpose(vsubq_f32(vsubq_f32(one, yy), zz),
                                 vmlaq_f32(xy, w, z2), vmlsq_f32(xz, w, y2), zero);
    float32x4x4_t r1 = transpose(vmlsq_f32(xy, w, z2), vsubq_f32(no_x, zz),
                                 vmlaq_f32(yz, w, x2), zero);
    float32x4x4_t r2 = transpose(vmlaq_f32(xz, w, y2), vmlsq_f32(yz, w, x2),
                                 vsubq_f32(no_x, yy), zero);
    vst1q_f32(m0, r0.val[0]);
    vst1q_f32(m0 + 4, r1.val[0]);
    vst1q_f32(m0 + 8, r2.val[0]);
    vst1q_f32(m1, r0.val[1]);
    vst1q_f32(m1 + 4, r1.val[1]);
    vst1q_f32(m1 + 8, r2.val[1]);
    vst1q_f32(m2, r0.val[2]);
    vst1q_f32(m2 + 4, r1.val[2]);
    vst1q_f32(m2 + 8, r2.val[2]);
    vst1q_f32(m3, r0.val[3]);
    vst1q_f32(m3 + 4, r1.val[3]);
    vst1q_f32(m3 + 8, r2.val[3]);
}
#endif

void clean_turns(float (*out)[16], const float (*q)[4], int n)
{
    /* From last to first, so that out may start where q does. */
#if USE_NEON
    if (n >= 4) {
        int k = n - 4;
        for (;;) {
            PREFETCH(q[k], -64);
            turns4(vld4q_f32(q[k]), out[k], out[k + 1], out[k + 2], out[k + 3]);
            if (k == 0)
                break;
            /* The first group may repeat rotations of the second. */
            k = k >= 4 ? k - 4 : 0;
        }
    } else if (n > 0) {
        int second = n > 1 ? 1 : 0, last = n - 1;
        float32x4x4_t v = transpose(vld1q_f32(q[0]), vld1q_f32(q[second]),
                                    vld1q_f32(q[last]), vld1q_f32(q[last]));
        turns4(v, out[0], out[second], out[last], out[last]);
    }
#else
    for (int k = n - 1; k >= 0; k--) {
        float x = q[k][0], y = q[k][1], z = q[k][2], w = q[k][3];
        float x2 = x + x, y2 = y + y, z2 = z + z;
        float *m = out[k];
        m[0] = 1.0f - y * y2 - z * z2;
        m[1] = x * y2 + w * z2;
        m[2] = x * z2 - w * y2;
        m[3] = 0.0f;
        m[4] = x * y2 - w * z2;
        m[5] = 1.0f - x * x2 - z * z2;
        m[6] = y * z2 + w * x2;
        m[7] = 0.0f;
        m[8] = x * z2 + w * y2;
        m[9] = y * z2 - w * x2;
        m[10] = 1.0f - x * x2 - y * y2;
        m[11] = 0.0f;
    }
#endif
}

/* ---- 03: animation ------------------------------------------------------ */

/* The largest whole number not above t; far outside the range of int16 any
 * number on the right side of it will do. */
INLINE int whole(float t)
{
#if USE_NEON
    float32x2_t v = vdup_n_f32(t);
    int32x2_t i = vcvt_s32_f32(v);
    int32x2_t down = if_positive(vsub_f32(vcvt_f32_s32(i), v));
    return vget_lane_s32(vqadd_s32(i, down), 0);
#else
    if (!(t > -40000.0f))
        return -40000;
    if (t > 40000.0f)
        return 40000;
    int i = (int)t;
    return (float)i > t ? i - 1 : i;
#endif
}

/* Finds the key that applies at t. Returns 1 if it must be mixed with the next
 * one, *u being the way between them, and 0 if it applies alone. */
INLINE int find_key(const CleanTrack *k, float t, int *key, Way *u)
{
    int n = k->keys;
    *key = 0;
    if (n <= 1)
        return 0;
    /* Halving without branches on the data: the times are few and compact. */
    const int16_t *base = k->time;
    int now = whole(t);
    do {
        int half = n >> 1;
        base = base[half] <= now ? base + half : base;
        n -= half;
    } while (n > 1);
    int i = (int)(base - k->time);
    *key = i;
    if (!k->blend || i + 1 >= k->keys)
        return 0;
    int before = base[0], after = base[1];
    if (before > now)
        return 0;
#if USE_NEON
    /* (t, 0) - (before, before - after) = (way done, whole way). */
    int32x2_t ends = vset_lane_s32(before - after, vdup_n_s32(before), 1);
    float32x2_t now2 = vset_lane_f32(0.0f, vdup_n_f32(t), 1);
    *u = quotient(vsub_f32(now2, vcvt_f32_s32(ends)));
#else
    *u = (t - (float)before) / (float)(after - before);
#endif
    return 1;
}

#if USE_NEON

/* Weighted mean, written so that both ends come out exactly. */
INLINE float32x4_t between(float32x4_t a, float32x4_t b, Way u)
{
    float32x2_t v = vsub_f32(vdup_n_f32(1.0f), u);
    return vmlaq_lane_f32(vmulq_lane_f32(a, v, 0), b, u, 0);
}

/* Weighted mean of a and b if they are close enough; the core of all mixes. */
INLINE int mix_close(float out[4], float32x4_t a, float32x4_t b, Way u, float close)
{
    float32x4_t p = vmulq_f32(a, b);
    float32x2_t c = vadd_f32(vget_low_f32(p), vget_high_f32(p));
    c = vpadd_f32(c, c);
    uint32x2_t sign = vand_u32(vreinterpret_u32_f32(c), vdup_n_u32(0x80000000u));
    b = vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(b), vcombine_u32(sign, sign)));
    float32x4_t r = between(a, b, u);
    float32x2_t spare = vsub_f32(vabs_f32(c), vdup_n_f32(close));
    if (vget_lane_s32(vreinterpret_s32_f32(spare), 0) < 0)
        return 0;
    vst1q_f32(out, r);
    return 1;
}

/* x, y, z of two keys, as stored, to two quaternions. */
INLINE void two_turns(float32x4_t *qa, float32x4_t *qb, int16x4_t a, int16x4_t b, float unit)
{
    float32x4_t fa = vmulq_n_f32(vcvtq_f32_s32(vmovl_s16(a)), unit);
    float32x4_t fb = vmulq_n_f32(vcvtq_f32_s32(vmovl_s16(b)), unit);
    float32x2_t xy = vpadd_f32(vmul_f32(vget_low_f32(fa), vget_low_f32(fa)),
                               vmul_f32(vget_low_f32(fb), vget_low_f32(fb)));
    float32x2_t z = vtrn_f32(vget_high_f32(fa), vget_high_f32(fb)).val[0];
    float32x2_t left = vsub_f32(vsub_f32(vdup_n_f32(1.0f), xy), vmul_f32(z, z));
    float32x2x2_t zw = vtrn_f32(z, roots(vmax_f32(left, vdup_n_f32(0.0f))));
    *qa = vcombine_f32(vget_low_f32(fa), zw.val[0]);
    *qb = vcombine_f32(vget_low_f32(fb), zw.val[1]);
}

INLINE void one_turn(float q[4], int16x4_t a, float unit)
{
    float32x4_t f = vmulq_n_f32(vcvtq_f32_s32(vmovl_s16(a)), unit);
    float32x4_t s = vmulq_f32(f, f);
    float32x2_t xy = vpadd_f32(vget_low_f32(s), vget_low_f32(s));
    float32x2_t left = vsub_f32(vsub_f32(vdup_n_f32(1.0f), xy), vget_high_f32(s));
    float32x2_t w = first_root(vmax_f32(left, vdup_n_f32(0.0f)));
    vst1q_f32(q, vcombine_f32(vget_low_f32(f), vtrn_f32(vget_high_f32(f), w).val[0]));
}

#else

INLINE int mix_close(float out[4], const float a[4], const float b[4], float u, float close)
{
    float c = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    if (!(fabsf(c) >= close))
        return 0;
    float v = 1.0f - u, s = c < 0.0f ? -u : u, r[4];
    for (int i = 0; i < 4; i++)
        r[i] = v * a[i] + s * b[i];
    memcpy(out, r, sizeof r);
    return 1;
}

INLINE void one_turn(float q[4], int x, int y, int z, float unit)
{
    float fx = (float)x * unit, fy = (float)y * unit, fz = (float)z * unit;
    float left = 1.0f - (fx * fx + fy * fy + fz * fz);
    q[0] = fx;
    q[1] = fy;
    q[2] = fz;
    q[3] = left > 0.0f ? sqrtf(left) : 0.0f;
}

#endif

int clean_read_turn16(float q[4], const CleanTrack *k, float t, float unit, float close)
{
    int i;
    Way u;
    int mix = find_key(k, t, &i, &u);
    const int16_t *s = (const int16_t *)k->key + 3 * i;
#if USE_NEON
    int16x4_t v = vdup_n_s16(0);
    if (!mix) {
        v = vld1_lane_s16(s, v, 0);
        v = vld1_lane_s16(s + 1, v, 1);
        v = vld1_lane_s16(s + 2, v, 2);
        one_turn(q, v, unit);
        return 1;
    }
    float32x4_t a, b;
    int16x4_t first = vld1_s16(s);
    v = vld1_lane_s16(s + 4, v, 0);
    v = vld1_lane_s16(s + 5, v, 1);
    two_turns(&a, &b, first, vext_s16(first, v, 3), unit);
    return mix_close(q, a, b, u, close);
#else
    if (!mix) {
        one_turn(q, s[0], s[1], s[2], unit);
        return 1;
    }
    float a[4], b[4];
    one_turn(a, s[0], s[1], s[2], unit);
    one_turn(b, s[3], s[4], s[5], unit);
    return mix_close(q, a, b, u, close);
#endif
}

int clean_read_turn8(float q[4], const CleanTrack *k, float t, float unit, float close)
{
    int i;
    Way u;
    int mix = find_key(k, t, &i, &u);
    const int8_t *s = (const int8_t *)k->key + 3 * i;
#if USE_NEON
    int8x8_t v = vdup_n_s8(0);
    v = vld1_lane_s8(s, v, 0);
    v = vld1_lane_s8(s + 1, v, 1);
    v = vld1_lane_s8(s + 2, v, 2);
    if (!mix) {
        one_turn(q, vget_low_s16(vmovl_s8(v)), unit);
        return 1;
    }
    v = vld1_lane_s8(s + 3, v, 4);
    v = vld1_lane_s8(s + 4, v, 5);
    v = vld1_lane_s8(s + 5, v, 6);
    int16x8_t wide = vmovl_s8(v);
    float32x4_t a, b;
    two_turns(&a, &b, vget_low_s16(wide), vget_high_s16(wide), unit);
    return mix_close(q, a, b, u, close);
#else
    if (!mix) {
        one_turn(q, s[0], s[1], s[2], unit);
        return 1;
    }
    float a[4], b[4];
    one_turn(a, s[0], s[1], s[2], unit);
    one_turn(b, s[3], s[4], s[5], unit);
    return mix_close(q, a, b, u, close);
#endif
}

INLINE void mix_places(float out[3], const float *a, const float *b, Way u)
{
#if USE_NEON
    store3(out, between(load3(a), load3(b), u));
#else
    float v = 1.0f - u;
    float x = v * a[0] + u * b[0], y = v * a[1] + u * b[1], z = v * a[2] + u * b[2];
    out[0] = x;
    out[1] = y;
    out[2] = z;
#endif
}

void clean_read_place(float p[3], const CleanTrack *k, float t)
{
    int i;
    Way u;
    int mix = find_key(k, t, &i, &u);
    const float *s = (const float *)k->key + 3 * i;
    if (mix) {
        mix_places(p, s, s + 3, u);
    } else {
        float x = s[0], y = s[1], z = s[2];
        p[0] = x;
        p[1] = y;
        p[2] = z;
    }
}

int clean_mix_turns(float out[4], const float a[4], const float b[4], float u, float close)
{
#if USE_NEON
    return mix_close(out, vld1q_f32(a), vld1q_f32(b), WAY(u), close);
#else
    return mix_close(out, a, b, u, close);
#endif
}

void clean_mix_places(float out[3], const float a[3], const float b[3], float u)
{
    mix_places(out, a, b, WAY(u));
}

/* ---- 04: skin and shadow volume ----------------------------------------- */

#if !USE_NEON
/* Adds weight * (place, 1) * bone to sum. */
INLINE void add_bone(float sum[4], const float place[3], const float *m, float weight)
{
    for (int j = 0; j < 4; j++)
        sum[j] += weight * (place[0] * m[j] + place[1] * m[4 + j] +
                            place[2] * m[8 + j] + m[12 + j]);
}
#endif

int clean_skin3(float (*out)[4], const CleanSkin3 *p, int n, const float (*bone)[16])
{
    /* A bone number times 4 is the number of its first row. */
#if USE_NEON
    const float *rows = bone[0];
    uint32x4_t largest = vdupq_n_u32(0);
    for (int k = 0; k < n; k++) {
        PREFETCH(&p[k], 128);
        const float *a = rows + 4 * p[k].bone[0];
        const float *b = rows + 4 * p[k].bone[1];
        const float *c = rows + 4 * p[k].bone[2];
        /* (x, y, z, 1) times each weight, then one long sum of rows, split in
         * two so that the additions need not wait for each other. */
        float32x4_t v = vsetq_lane_f32(1.0f, load3(p[k].place), 3);
        float32x2_t wab = vld1_f32(p[k].weight), wc = vld1_dup_f32(p[k].weight + 2);
        float32x4_t va = vmulq_lane_f32(v, wab, 0);
        float32x4_t vb = vmulq_lane_f32(v, wab, 1);
        float32x4_t vc = vmulq_lane_f32(v, wc, 0);
        float32x4_t s = vmulq_lane_f32(vld1q_f32(a), vget_low_f32(va), 0);
        float32x4_t t = vmulq_lane_f32(vld1q_f32(a + 4), vget_low_f32(va), 1);
        s = vmlaq_lane_f32(s, vld1q_f32(a + 8), vget_high_f32(va), 0);
        t = vmlaq_lane_f32(t, vld1q_f32(a + 12), vget_high_f32(va), 1);
        s = vmlaq_lane_f32(s, vld1q_f32(b), vget_low_f32(vb), 0);
        t = vmlaq_lane_f32(t, vld1q_f32(b + 4), vget_low_f32(vb), 1);
        s = vmlaq_lane_f32(s, vld1q_f32(b + 8), vget_high_f32(vb), 0);
        t = vmlaq_lane_f32(t, vld1q_f32(b + 12), vget_high_f32(vb), 1);
        s = vmlaq_lane_f32(s, vld1q_f32(c), vget_low_f32(vc), 0);
        t = vmlaq_lane_f32(t, vld1q_f32(c + 4), vget_low_f32(vc), 1);
        s = vmlaq_lane_f32(s, vld1q_f32(c + 8), vget_high_f32(vc), 0);
        t = vmlaq_lane_f32(t, vld1q_f32(c + 12), vget_high_f32(vc), 1);
        s = vaddq_f32(s, t);
        vst1q_f32(out[k], s);
        largest = vmaxq_u32(largest, magnitude(s));
    }
    return all_finite(largest);
#else
    uint32_t largest = 0;
    for (int k = 0; k < n; k++) {
        float s[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        for (int i = 0; i < 3; i++)
            add_bone(s, p[k].place, bone[p[k].bone[i] >> 2], p[k].weight[i]);
        memcpy(out[k], s, sizeof s);
        largest = largest_of(s, 4, largest);
    }
    return largest < NOT_FINITE;
#endif
}

int clean_skin1(float (*out)[4], const CleanSkin1 *p, int n, const float (*bone)[16])
{
#if USE_NEON
    if (n <= 0)
        return 1;
    /* Neighbouring points often share a bone, which then stays loaded. */
    const float *rows = bone[0];
    int held = p[0].bone[0];
    const float *m = rows + 4 * held;
    float32x4_t r0 = vld1q_f32(m), r1 = vld1q_f32(m + 4);
    float32x4_t r2 = vld1q_f32(m + 8), r3 = vld1q_f32(m + 12);
    uint32x4_t largest = vdupq_n_u32(0);
    for (int k = 0; k < n; k++) {
        PREFETCH(&p[k], 128);
        int this_bone = p[k].bone[0];
        if (this_bone != held) {
            held = this_bone;
            m = rows + 4 * held;
            r0 = vld1q_f32(m);
            r1 = vld1q_f32(m + 4);
            r2 = vld1q_f32(m + 8);
            r3 = vld1q_f32(m + 12);
        }
        float32x2_t xy = vld1_f32(p[k].place), z = vld1_dup_f32(p[k].place + 2);
        float32x4_t s = vmlaq_lane_f32(r3, r0, xy, 0);
        s = vmlaq_lane_f32(s, r1, xy, 1);
        s = vmlaq_lane_f32(s, r2, z, 0);
        vst1q_f32(out[k], s);
        largest = vmaxq_u32(largest, magnitude(s));
    }
    return all_finite(largest);
#else
    uint32_t largest = 0;
    for (int k = 0; k < n; k++) {
        float s[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        add_bone(s, p[k].place, bone[p[k].bone[0] >> 2], 1.0f);
        memcpy(out[k], s, sizeof s);
        largest = largest_of(s, 4, largest);
    }
    return largest < NOT_FINITE;
#endif
}

INLINE void face_normal(float out[4], const float *a, const float *b, const float *c)
{
    float ex = b[0] - a[0], ey = b[1] - a[1], ez = b[2] - a[2];
    float fx = c[0] - b[0], fy = c[1] - b[1], fz = c[2] - b[2];
    out[0] = ey * fz - ez * fy;
    out[1] = ez * fx - ex * fz;
    out[2] = ex * fy - ey * fx;
    out[3] = a[3];
}

#if USE_NEON
/* One corner of four faces, as columns. */
INLINE float32x4x4_t corners(const float (*point)[4], const int16_t (*f)[6], int corner)
{
    return transpose(vld1q_f32(point[f[0][corner]]), vld1q_f32(point[f[1][corner]]),
                     vld1q_f32(point[f[2][corner]]), vld1q_f32(point[f[3][corner]]));
}
#endif

void clean_face_normals(float (*out)[4], const float (*point)[4],
                        const int16_t (*face)[6], int faces)
{
    int k = 0;
#if USE_NEON
    while (k + 4 <= faces) {
        PREFETCH(face[k], 128);
        PREFETCH(face[k], 160);
        float32x4x4_t a = corners(point, face + k, 0);
        float32x4x4_t b = corners(point, face + k, 1);
        float32x4x4_t c = corners(point, face + k, 2);
        float32x4_t ex = vsubq_f32(b.val[0], a.val[0]), fx = vsubq_f32(c.val[0], b.val[0]);
        float32x4_t ey = vsubq_f32(b.val[1], a.val[1]), fy = vsubq_f32(c.val[1], b.val[1]);
        float32x4_t ez = vsubq_f32(b.val[2], a.val[2]), fz = vsubq_f32(c.val[2], b.val[2]);
        float32x4x4_t r;
        r.val[0] = vmlsq_f32(vmulq_f32(ey, fz), ez, fy);
        r.val[1] = vmlsq_f32(vmulq_f32(ez, fx), ex, fz);
        r.val[2] = vmlsq_f32(vmulq_f32(ex, fy), ey, fx);
        r.val[3] = a.val[3];
        vst4q_f32(out[k], r);
        k += 4;
    }
#endif
    for (; k < faces; k++)
        face_normal(out[k], point[face[k][0]], point[face[k][1]], point[face[k][2]]);
}

/* Largest of n point numbers, negative ones counting as very large. */
INLINE unsigned largest_number(const int16_t *v, int n)
{
    unsigned most = 0;
    int i = 0;
#if USE_NEON
    if (n >= 8) {
        uint16x8_t m = vdupq_n_u16(0);
        for (; i + 8 <= n; i += 8) {
            PREFETCH(v + i, 96);
            m = vmaxq_u16(m, vreinterpretq_u16_s16(vld1q_s16(v + i)));
        }
        m = vmaxq_u16(m, vreinterpretq_u16_s16(vld1q_s16(v + n - 8)));
        uint16x4_t h = vpmax_u16(vget_low_u16(m), vget_high_u16(m));
        h = vpmax_u16(h, h);
        h = vpmax_u16(h, h);
        return vget_lane_u16(h, 0);
    }
#endif
    for (; i < n; i++)
        if ((uint16_t)v[i] > most)
            most = (uint16_t)v[i];
    return most;
}

#define NOT_SEEN 0xffffu

/* Output number of point i; its displaced copy is the next number. Writes both
 * the first time the point is met. */
INLINE unsigned shadow_point(float (*out)[3], uint16_t *seen, unsigned *count,
                                    const float (*point)[4], const float away[3], int i)
{
    unsigned at = seen[i];
    if (at != NOT_SEEN)
        return at;
    at = *count;
    *count = at + 2;
    seen[i] = (uint16_t)at;
    float *o = out[at];
    const float *p = point[i];
#if USE_NEON
    float32x4_t near_end = vld1q_f32(p);
    float32x4_t far_end = vaddq_f32(near_end, load3(away));
    vst1_f32(o, vget_low_f32(near_end));
    vst1_f32(o + 2, vtrn_f32(vget_high_f32(near_end), vget_low_f32(far_end)).val[0]);
    vst1_f32(o + 4, vext_f32(vget_low_f32(far_end), vget_high_f32(far_end), 1));
#else
    for (int j = 0; j < 3; j++) {
        o[j] = p[j];
        o[3 + j] = p[j] + away[j];
    }
#endif
    return at;
}

int clean_shadow_volume(float (*out)[3], uint16_t *index, int *indices,
                        const float (*point)[4], const float away[3],
                        const int16_t (*edge)[2], int edges,
                        const int16_t (*face)[3], int faces,
                        int room_points, int room_indices)
{
    uint16_t seen[CLEAN_SHADOW_POINTS];
    unsigned count = 0, room = room_points > 0 ? (unsigned)room_points : 0;
    *indices = 0;
    if (edges < 0 || faces < 0 || (edges == 0 && faces == 0))
        return 0;
    if ((int64_t)6 * ((int64_t)edges + faces) > room_indices)
        return 0;

    /* Knowing the largest number keeps the table of seen points short. */
    unsigned most = 0;
    if (edges)
        most = largest_number(edge[0], 2 * edges);
    if (faces) {
        unsigned m = largest_number(face[0], 3 * faces);
        most = m > most ? m : most;
    }
    if (most >= CLEAN_SHADOW_POINTS)
        return 0;
    memset(seen, 0xff, (most + 1) * sizeof seen[0]);

    uint16_t *to = index;
    for (int k = 0; k < faces; k++) {
        /* With room for six more points, no single point needs checking. */
        if (count + 6 > room) {
            unsigned needed = count;
            const int16_t *f = face[k];
            needed += seen[f[0]] == NOT_SEEN ? 2 : 0;
            needed += seen[f[1]] == NOT_SEEN && f[1] != f[0] ? 2 : 0;
            needed += seen[f[2]] == NOT_SEEN && f[2] != f[0] && f[2] != f[1] ? 2 : 0;
            if (needed > room)
                return 0;
        }
        unsigned a = shadow_point(out, seen, &count, point, away, face[k][0]);
        unsigned b = shadow_point(out, seen, &count, point, away, face[k][1]);
        unsigned c = shadow_point(out, seen, &count, point, away, face[k][2]);
        to[0] = (uint16_t)a;
        to[1] = (uint16_t)c;
        to[2] = (uint16_t)b;
        to[3] = (uint16_t)(a + 1);
        to[4] = (uint16_t)(b + 1);
        to[5] = (uint16_t)(c + 1);
        to += 6;
    }
    for (int k = 0; k < edges; k++) {
        if (count + 4 > room) {
            unsigned needed = count;
            const int16_t *e = edge[k];
            needed += seen[e[0]] == NOT_SEEN ? 2 : 0;
            needed += seen[e[1]] == NOT_SEEN && e[1] != e[0] ? 2 : 0;
            if (needed > room)
                return 0;
        }
        unsigned a = shadow_point(out, seen, &count, point, away, edge[k][0]);
        unsigned b = shadow_point(out, seen, &count, point, away, edge[k][1]);
        to[0] = (uint16_t)a;
        to[1] = (uint16_t)(a + 1);
        to[2] = (uint16_t)b;
        to[3] = (uint16_t)(a + 1);
        to[4] = (uint16_t)(b + 1);
        to[5] = (uint16_t)b;
        to += 6;
    }
    *indices = 6 * (edges + faces);
    return (int)count;
}

/* ---- 05: box query ------------------------------------------------------ */

/* One version for every machine: the cost is in fetching scattered objects,
 * and comparisons that decide a branch are cheapest in core registers. */

/* An integer in the same order as the float at p, with -0 equal to 0. */
INLINE int32_t rank(const void *p)
{
    uint32_t bits;
    memcpy(&bits, p, sizeof bits);
    return (int32_t)(bits >> 31 ? 0x80000000u - bits : bits);
}

typedef struct {
    int32_t min[3], max[3];
} Ranks;

INLINE int touches(const uint8_t *box, const Ranks *q)
{
    return rank(box) <= q->max[0] && rank(box + 12) >= q->min[0] &&
           rank(box + 8) <= q->max[2] && rank(box + 20) >= q->min[2] &&
           rank(box + 4) <= q->max[1] && rank(box + 16) >= q->min[1];
}

/* Twice the middle of a box in x. */
INLINE float twice_middle(const uint8_t *box)
{
    float a, b;
    memcpy(&a, box, sizeof a);
    memcpy(&b, box + 12, sizeof b);
    return a + b;
}

INLINE const uint8_t *object(const CleanWorld *w, uint32_t item)
{
    return w->base + (item & w->mask);
}

INLINE int is_always(const CleanWorld *w, const uint8_t *thing)
{
    return (thing[w->flag_at] & w->flag_bit) != 0;
}

/* A box may lie across two cache lines. */
INLINE void fetch_box(const CleanWorld *w, uint32_t item)
{
    PREFETCH(object(w, item), w->box_at);
    PREFETCH(object(w, item), w->box_at + 20);
}

/* How far ahead of the scan boxes are fetched. */
#define AHEAD 4

/* Fetches the first boxes of a scan that starts at i. */
static void fetch_first(const CleanWorld *w, const CleanList *list, int i)
{
    for (int k = i; k < i + AHEAD && k < list->count; k++)
        fetch_box(w, list->items[k]);
}

/* The slack in these two covers rounding here and in whatever computed the
 * order of the still list and its widest. */
INLINE float lowest_middle(const CleanWorld *w, float min_x)
{
    return 2.0f * (min_x - w->widest) - 0x1p-20f * (fabsf(min_x) + w->widest);
}

INLINE float highest_middle(const CleanWorld *w, float max_x)
{
    return 2.0f * (max_x + w->widest) + 0x1p-20f * (fabsf(max_x) + w->widest);
}

/* A place in the still list from which a scan misses nothing: every ordered
 * thing before it has twice its middle below low. */
static int first_still(const CleanWorld *w, float low)
{
    const uint32_t *items = w->still.items;
    int from = 0, to = w->still.count;
    /* The last few are left to the scan, which fetches ahead; each step here
     * has to wait for memory. */
    while (to - from > 8) {
        int middle = from + (to - from) / 2, i = middle;
        const uint8_t *thing = NULL;
        for (; i < to; i++) {
            thing = object(w, items[i]);
            PREFETCH(thing, w->box_at); /* while the flag is on its way */
            if (!is_always(w, thing))
                break;
        }
        if (i < to && twice_middle(thing + w->box_at) < low)
            from = i + 1;
        else
            to = middle;
    }
    return from;
}

void clean_box_query(const CleanWorld *w, const float min[3], const float max[3],
                     int (*visit)(void *user, int list, uint32_t item), void *user)
{
    float min_x = min[0], max_x = max[0];
    Ranks q;
    for (int j = 0; j < 3; j++) {
        q.min[j] = rank(min + j);
        q.max[j] = rank(max + j);
    }

    /* visit may move or resize the lists, so both loops take items and count
     * from w again at every step. */

    /* Moving things are in order of min x: past the box, nothing can touch. */
    fetch_first(w, &w->moving, 0);
    for (int i = 0; i < w->moving.count; i++) {
        const uint32_t *items = w->moving.items;
        if (i + AHEAD < w->moving.count)
            fetch_box(w, items[i + AHEAD]);
        uint32_t item = items[i];
        const uint8_t *thing = object(w, item), *box = thing + w->box_at;
        if (touches(box, &q)) {
            if (visit(user, 0, item))
                return;
        } else if (rank(box) > q.max[0] && !is_always(w, thing)) {
            break;
        }
    }

    /* Still things are in order of their middle in x, and one that touches has
     * its middle within `widest` of the box. */
    int i = first_still(w, lowest_middle(w, min_x));
    float high = highest_middle(w, max_x);
    fetch_first(w, &w->still, i);
    for (; i < w->still.count; i++) {
        const uint32_t *items = w->still.items;
        if (i + AHEAD < w->still.count)
            fetch_box(w, items[i + AHEAD]);
        uint32_t item = items[i];
        const uint8_t *thing = object(w, item), *box = thing + w->box_at;
        if (touches(box, &q)) {
            if (visit(user, 1, item))
                return;
            high = highest_middle(w, max_x); /* new things may be wider */
        } else if (rank(box) > q.max[0] && twice_middle(box) > high && !is_always(w, thing)) {
            break;
        }
    }
}

/* ---- 06: buffer reading and turned box ---------------------------------- */

int clean_take(void *restrict out, const uint8_t *buffer, uint32_t *at, uint32_t filled, uint32_t n)
{
    uint32_t from = *at;
    /* Subtracting instead of adding: from + n could wrap round. */
    if (from > filled || n > filled - from)
        return 0;
    *at = from + n;

    /* Short sizes are copied here, without a call. Copying the first and the
     * last few bytes, which may overlap, needs one test for a range of sizes. */
    uint8_t *to = out;
    const uint8_t *b = buffer + from;
    if (n > 16) {
        memcpy(to, b, n);
    } else if (n >= 8) {
        uint32_t w0, w1, w2, w3;
        memcpy(&w0, b, 4);
        memcpy(&w1, b + 4, 4);
        memcpy(&w2, b + n - 8, 4);
        memcpy(&w3, b + n - 4, 4);
#if defined(__GNUC__) && defined(__arm__)
        /* Keeps the words in core registers. Compilers would pair them up in
         * NEON ones, and the caller, which usually reads the value at once,
         * would wait for the NEON store. */
        __asm__("" : "+r"(w0), "+r"(w1), "+r"(w2), "+r"(w3));
#endif
        memcpy(to, &w0, 4);
        memcpy(to + 4, &w1, 4);
        memcpy(to + n - 8, &w2, 4);
        memcpy(to + n - 4, &w3, 4);
    } else if (n >= 4) {
        memcpy(to, b, 4);
        memcpy(to + n - 4, b + n - 4, 4);
    } else if (n) {
        to[0] = b[0];
        to[n >> 1] = b[n >> 1];
        to[n - 1] = b[n - 1];
    }
    return 1;
}

int clean_point_in_box(const CleanTurnedBox *b, const float p[3])
{
#if USE_NEON
    float32x4_t d = vsubq_f32(load3(p), load3(b->centre));
    /* Columns of the axes, the third axis taking up both upper lanes. */
    float32x2x3_t low = vld3_f32(b->axis[0]), high = vld3_dup_f32(b->axis[2]);
    float32x4_t s = vmulq_lane_f32(vcombine_f32(low.val[0], high.val[0]), vget_low_f32(d), 0);
    s = vmlaq_lane_f32(s, vcombine_f32(low.val[1], high.val[1]), vget_low_f32(d), 1);
    s = vmlaq_lane_f32(s, vcombine_f32(low.val[2], high.val[2]), vget_high_f32(d), 0);
    /* Beyond a side the excess is above 0, as an integer too. */
    int32x4_t excess = vreinterpretq_s32_f32(vsubq_f32(vabsq_f32(s), load3(b->half)));
    int32x2_t most = vpmax_s32(vget_low_s32(excess), vget_high_s32(excess));
    most = vpmax_s32(most, most);
    return vget_lane_s32(most, 0) <= 0;
#else
    float x = p[0] - b->centre[0], y = p[1] - b->centre[1], z = p[2] - b->centre[2];
    for (int k = 0; k < 3; k++)
        if (fabsf(x * b->axis[k][0] + y * b->axis[k][1] + z * b->axis[k][2]) > b->half[k])
            return 0;
    return 1;
#endif
}
