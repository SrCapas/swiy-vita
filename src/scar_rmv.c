/* scar_rmv.c - the pictures of the game's movies. The PS2 decodes them with its image unit (IPU, command IDEC): each one stands alone and holds intra
 * macroblocks as MPEG-2 (ISO/IEC 13818-2) codes them, 4:2:0, with a byte of options in front and the code 000001B0 behind:
 *
 *   byte      bits 0-1 precision of the first coefficient; 0x04 field/frame bit; 0x10 other scan; 0x20 other table; 0x40 other quantiser; 0x80 MPEG-1
 *   per block 1 (not before the first), then 1 or 01 + 5 bits of quantiser, then 4 luma and 2 chroma blocks (tables B-12, B-13, B-14)
 *
 * Every picture of this disc has 0 in the options, so only that is written here; anything else is refused. Written from the standard's tables. */
#include <string.h>
#include "scar_rmv.h"
#if defined(__ARM_NEON) && !defined(SCAR_RMV_PLAIN)
#include <arm_neon.h>
#endif
#pragma GCC optimize("O3")

static const uint8_t zigzag[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
static const uint8_t weight[64] = {                                   /* the default intra matrix (6.3.11) */
    8, 16, 19, 22, 26, 27, 29, 34, 16, 16, 22, 24, 27, 29, 34, 37, 19, 22, 26, 27, 29, 34, 34, 38, 22, 22, 26, 27, 29, 34, 37, 40,
    22, 26, 27, 29, 32, 35, 40, 48, 26, 27, 29, 32, 35, 40, 48, 58, 26, 27, 29, 34, 38, 46, 56, 69, 27, 29, 35, 38, 46, 56, 69, 83};
/* table B-14 without the sign: code, length; for each run the levels from 1 up */
static const uint8_t levels[32] = {40, 18, 5, 4, 3, 3, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
static const uint8_t b14[111][2] = {
    {3, 2}, {4, 4}, {5, 5}, {6, 7}, {0x26, 8}, {0x21, 8}, {0xa, 10}, {0x1d, 12}, {0x18, 12}, {0x13, 12}, {0x10, 12}, {0x1a, 13}, {0x19, 13}, {0x18, 13},
    {0x17, 13}, {0x1f, 14}, {0x1e, 14}, {0x1d, 14}, {0x1c, 14}, {0x1b, 14}, {0x1a, 14}, {0x19, 14}, {0x18, 14}, {0x17, 14}, {0x16, 14}, {0x15, 14},
    {0x14, 14}, {0x13, 14}, {0x12, 14}, {0x11, 14}, {0x10, 14}, {0x18, 15}, {0x17, 15}, {0x16, 15}, {0x15, 15}, {0x14, 15}, {0x13, 15}, {0x12, 15},
    {0x11, 15}, {0x10, 15},
    {3, 3}, {6, 6}, {0x25, 8}, {0xc, 10}, {0x1b, 12}, {0x16, 13}, {0x15, 13}, {0x1f, 15}, {0x1e, 15}, {0x1d, 15}, {0x1c, 15}, {0x1b, 15}, {0x1a, 15},
    {0x19, 15}, {0x13, 16}, {0x12, 16}, {0x11, 16}, {0x10, 16},
    {5, 4}, {4, 7}, {0xb, 10}, {0x14, 12}, {0x14, 13}, {7, 5}, {0x24, 8}, {0x1c, 12}, {0x13, 13}, {6, 5}, {0xf, 10}, {0x12, 12}, {7, 6}, {9, 10}, {0x12, 13},
    {5, 6}, {0x1e, 12}, {0x14, 16}, {4, 6}, {0x15, 12}, {7, 7}, {0x11, 12}, {5, 7}, {0x11, 13}, {0x27, 8}, {0x10, 13}, {0x23, 8}, {0x1a, 16},
    {0x22, 8}, {0x19, 16}, {0x20, 8}, {0x18, 16}, {0xe, 10}, {0x17, 16}, {0xd, 10}, {0x16, 16}, {8, 10}, {0x15, 16},
    {0x1f, 12}, {0x1a, 12}, {0x19, 12}, {0x17, 12}, {0x16, 12}, {0x1f, 13}, {0x1e, 13}, {0x1d, 13}, {0x1c, 13}, {0x1b, 13}, {0x1f, 16}, {0x1e, 16},
    {0x1d, 16}, {0x1c, 16}, {0x1b, 16}};
enum {BAD = 0, END = 254, ESCAPE = 255};
typedef struct { uint8_t len, run, level; } Code;                     /* len with the sign; level END / ESCAPE */
static Code near_[1024], far_[1024];                                  /* by the first 10 bits; codes that begin with six zeros: by bits 7 to 16 */
static uint8_t dc_len[2][1024], dc_size[2][1024];
static uint8_t turned[64];                                            /* the zigzag, columns first */
static uint8_t clamp_[1024];
#define CLAMP(v) clamp_[((v) + 384) & 1023]

static void fill(Code *t, int bits, uint32_t code, int len, Code c)
{
    for (uint32_t k = code << (bits - len); k < (code + 1) << (bits - len); k++) t[k] = c;
}
static void tables(void)
{
    static int done;
    if (done) return;
    int at = 0;
    for (int run = 0; run < 32; run++)
        for (int l = 1; l <= levels[run]; l++, at++) {
            const int len = b14[at][1];
            const Code c = {(uint8_t)(len + 1), (uint8_t)run, (uint8_t)l};
            if (len < 10) fill(near_, 10, b14[at][0], len, c);
            else fill(far_, 10, b14[at][0], len - 6, c);              /* all of them begin with six zeros */
        }
    fill(near_, 10, 2, 2, (Code){2, 0, END});
    fill(near_, 10, 1, 6, (Code){6, 0, ESCAPE});
    static const uint16_t dc[2][12][2] = {
        {{4, 3}, {0, 2}, {1, 2}, {5, 3}, {6, 3}, {14, 4}, {30, 5}, {62, 6}, {126, 7}, {254, 8}, {510, 9}, {511, 9}},
        {{0, 2}, {1, 2}, {2, 2}, {6, 3}, {14, 4}, {30, 5}, {62, 6}, {126, 7}, {254, 8}, {510, 9}, {1022, 10}, {1023, 10}}};
    for (int k = 0; k < 2; k++)
        for (int s = 0; s < 12; s++)
            for (uint32_t v = (uint32_t)dc[k][s][0] << (10 - dc[k][s][1]); v < (uint32_t)(dc[k][s][0] + 1) << (10 - dc[k][s][1]); v++) {
                dc_len[k][v] = (uint8_t)dc[k][s][1];
                dc_size[k][v] = (uint8_t)s;
            }
    for (int v = 0; v < 1024; v++) clamp_[v] = (uint8_t)(v < 384 ? 0 : v > 639 ? 255 : v - 384);
    for (int k = 0; k < 64; k++) turned[k] = (uint8_t)(zigzag[k] >> 3 | (zigzag[k] & 7) << 3);
    done = 1;
}

/* the bits, by their place: 25 good ones at the top of a word wherever it begins. A few bytes behind the end are read: see scar_rmv.h */
typedef struct { const uint8_t *p; uint32_t at; } Bits;
static inline uint32_t word(const Bits *s)
{
    uint32_t v;
    memcpy(&v, s->p + (s->at >> 3), 4);
    return __builtin_bswap32(v) << (s->at & 7);
}

/* the inverse transform (Wang's fast one, 11-bit cosines). b: the values, columns first */
enum {W1 = 2841, W2 = 2676, W3 = 2408, W5 = 1609, W6 = 1108, W7 = 565};
#if defined(__ARM_NEON) && !defined(SCAR_RMV_PLAIN)
/* the same sums, four lines or columns at a time; `up`: the first value's shift, `half`: the rounding in it, `cut`: the bits the products lose */
static inline __attribute__((always_inline)) void four(const int16x4_t i[8], int32x4_t o[8], const int up, const int half, const int cut)
{
    static const int16_t w[8] = {W1, W2, W3, W5, W6, W7, 0, 0};
    const int16x4_t a = vld1_s16(w), c = vld1_s16(w + 4);
    int32x4_t x0 = vaddq_s32(vshlq_n_s32(vmovl_s16(i[0]), 8), vdupq_n_s32(half >> (up - 8))), x1 = vshlq_n_s32(vmovl_s16(i[4]), 8);
    if (up > 8) { x0 = vshlq_n_s32(vmovl_s16(i[0]), 11); x0 = vaddq_s32(x0, vdupq_n_s32(half)); x1 = vshlq_n_s32(vmovl_s16(i[4]), 11); }
    int32x4_t x4 = vmlal_lane_s16(vmull_lane_s16(i[1], a, 0), i[7], c, 1), x5 = vmlsl_lane_s16(vmull_lane_s16(i[1], c, 1), i[7], a, 0);
    int32x4_t x6 = vmlal_lane_s16(vmull_lane_s16(i[5], a, 3), i[3], a, 2), x7 = vmlsl_lane_s16(vmull_lane_s16(i[5], a, 2), i[3], a, 3);
    int32x4_t x3 = vmlal_lane_s16(vmull_lane_s16(i[2], a, 1), i[6], c, 0), x2 = vmlsl_lane_s16(vmull_lane_s16(i[2], c, 0), i[6], a, 1), x8;
    if (cut) {
        x4 = vrshrq_n_s32(x4, 3); x5 = vrshrq_n_s32(x5, 3); x6 = vrshrq_n_s32(x6, 3);
        x7 = vrshrq_n_s32(x7, 3); x3 = vrshrq_n_s32(x3, 3); x2 = vrshrq_n_s32(x2, 3);
    }
    x8 = vaddq_s32(x0, x1); x0 = vsubq_s32(x0, x1);
    x1 = vaddq_s32(x4, x6); x4 = vsubq_s32(x4, x6); x6 = vaddq_s32(x5, x7); x5 = vsubq_s32(x5, x7);
    x7 = vaddq_s32(x8, x3); x8 = vsubq_s32(x8, x3); x3 = vaddq_s32(x0, x2); x0 = vsubq_s32(x0, x2);
    x2 = vrshrq_n_s32(vmulq_n_s32(vaddq_s32(x4, x5), 181), 8);
    x4 = vrshrq_n_s32(vmulq_n_s32(vsubq_s32(x4, x5), 181), 8);
    o[0] = vaddq_s32(x7, x1); o[1] = vaddq_s32(x3, x2); o[2] = vaddq_s32(x0, x4); o[3] = vaddq_s32(x8, x6);
    o[4] = vsubq_s32(x8, x6); o[5] = vsubq_s32(x0, x4); o[6] = vsubq_s32(x3, x2); o[7] = vsubq_s32(x7, x1);
}
static void transform(const int16_t *b, uint8_t *o, int stride)
{
    int16x4_t i[8], t[2][8], m[2][8];
    int32x4_t r[8];
    for (int k = 0; k < 2; k++) {                                     /* lines 0 to 3, 4 to 7 */
        for (int x = 0; x < 8; x++) i[x] = vld1_s16(b + 8 * x + 4 * k);
        four(i, r, 11, 128, 0);
        for (int x = 0; x < 8; x++) t[k][x] = vqshrn_n_s32(r[x], 8);
        for (int h = 0; h < 2; h++) {                                 /* turned: m[h][y], the columns 4h to 4h + 3 of the line y */
            const int16x4x2_t p = vtrn_s16(t[k][4 * h], t[k][4 * h + 1]), q = vtrn_s16(t[k][4 * h + 2], t[k][4 * h + 3]);
            const int32x2x2_t u = vtrn_s32(vreinterpret_s32_s16(p.val[0]), vreinterpret_s32_s16(q.val[0]));
            const int32x2x2_t v = vtrn_s32(vreinterpret_s32_s16(p.val[1]), vreinterpret_s32_s16(q.val[1]));
            m[h][4 * k] = vreinterpret_s16_s32(u.val[0]); m[h][4 * k + 1] = vreinterpret_s16_s32(v.val[0]);
            m[h][4 * k + 2] = vreinterpret_s16_s32(u.val[1]); m[h][4 * k + 3] = vreinterpret_s16_s32(v.val[1]);
        }
    }
    int16x4_t e[2][8];
    for (int h = 0; h < 2; h++) {
        four(m[h], r, 8, 8192, 3);
        for (int y = 0; y < 8; y++) e[h][y] = vshrn_n_s32(r[y], 14);
    }
    for (int y = 0; y < 8; y++) vst1_u8(o + y * stride, vqmovun_s16(vcombine_s16(e[0][y], e[1][y])));
}
#else
static void line_(int32_t *b)
{
    int32_t x0, x1 = b[4] * 2048, x2 = b[6], x3 = b[2], x4 = b[1], x5 = b[7], x6 = b[5], x7 = b[3], x8;
    if (!(x1 | x2 | x3 | x4 | x5 | x6 | x7)) { const int32_t v = b[0] * 8; for (int k = 0; k < 8; k++) b[k] = v; return; }
    x0 = b[0] * 2048 + 128;
    x8 = W7 * (x4 + x5); x4 = x8 + (W1 - W7) * x4; x5 = x8 - (W1 + W7) * x5;
    x8 = W3 * (x6 + x7); x6 = x8 - (W3 - W5) * x6; x7 = x8 - (W3 + W5) * x7;
    x8 = x0 + x1; x0 -= x1;
    x1 = W6 * (x3 + x2); x2 = x1 - (W2 + W6) * x2; x3 = x1 + (W2 - W6) * x3;
    x1 = x4 + x6; x4 -= x6; x6 = x5 + x7; x5 -= x7;
    x7 = x8 + x3; x8 -= x3; x3 = x0 + x2; x0 -= x2;
    x2 = (181 * (x4 + x5) + 128) >> 8; x4 = (181 * (x4 - x5) + 128) >> 8;
    b[0] = (x7 + x1) >> 8; b[1] = (x3 + x2) >> 8; b[2] = (x0 + x4) >> 8; b[3] = (x8 + x6) >> 8;
    b[4] = (x8 - x6) >> 8; b[5] = (x0 - x4) >> 8; b[6] = (x3 - x2) >> 8; b[7] = (x7 - x1) >> 8;
}
static void column(const int32_t *b, uint8_t *o, int stride)
{
    int32_t x0, x1 = b[32] * 256, x2 = b[48], x3 = b[16], x4 = b[8], x5 = b[56], x6 = b[40], x7 = b[24], x8;
    if (!(x1 | x2 | x3 | x4 | x5 | x6 | x7)) { const uint8_t v = CLAMP((b[0] + 32) >> 6); for (int k = 0; k < 8; k++) o[k * stride] = v; return; }
    x0 = b[0] * 256 + 8192;
    x8 = W7 * (x4 + x5) + 4; x4 = (x8 + (W1 - W7) * x4) >> 3; x5 = (x8 - (W1 + W7) * x5) >> 3;
    x8 = W3 * (x6 + x7) + 4; x6 = (x8 - (W3 - W5) * x6) >> 3; x7 = (x8 - (W3 + W5) * x7) >> 3;
    x8 = x0 + x1; x0 -= x1;
    x1 = W6 * (x3 + x2) + 4; x2 = (x1 - (W2 + W6) * x2) >> 3; x3 = (x1 + (W2 - W6) * x3) >> 3;
    x1 = x4 + x6; x4 -= x6; x6 = x5 + x7; x5 -= x7;
    x7 = x8 + x3; x8 -= x3; x3 = x0 + x2; x0 -= x2;
    x2 = (181 * (x4 + x5) + 128) >> 8; x4 = (181 * (x4 - x5) + 128) >> 8;
    o[0] = CLAMP((x7 + x1) >> 14); o[stride] = CLAMP((x3 + x2) >> 14); o[2 * stride] = CLAMP((x0 + x4) >> 14); o[3 * stride] = CLAMP((x8 + x6) >> 14);
    o[4 * stride] = CLAMP((x8 - x6) >> 14); o[5 * stride] = CLAMP((x0 - x4) >> 14); o[6 * stride] = CLAMP((x3 - x2) >> 14);
    o[7 * stride] = CLAMP((x7 - x1) >> 14);
}

static void transform(const int16_t *b, uint8_t *o, int stride)
{
    int32_t t[64];
    for (int y = 0; y < 8; y++) { for (int x = 0; x < 8; x++) t[8 * y + x] = b[8 * x + y]; line_(t + 8 * y); }
    for (int x = 0; x < 8; x++) column(t + x, o + x, stride);
}
#endif

/* one 8 x 8 block; 0 = the codes make no sense */
static int block(Bits *s, int chroma, int *dc, const uint16_t *scale, uint8_t *o, int stride)
{
    int16_t b[64];
    int at = 0, sum;
    uint32_t v = word(s);
    const int size = dc_size[chroma][v >> 22], len = dc_len[chroma][v >> 22];
    if (size) {
        const int d = (int)(v << len >> (32 - size));
        *dc += d >> (size - 1) ? d : d - (1 << size) + 1;
    }
    s->at += (uint32_t)(len + size);
    v = word(s);
    if (v >> 30 == 2) {                                               /* flat: most blocks of dark pictures */
        s->at += 2;
        const uint8_t f = CLAMP(*dc);
        for (int y = 0; y < 8; y++) memset(o + y * stride, f, 8);
        return 1;
    }
    memset(b, 0, sizeof b);
    sum = *dc * 8;
    b[0] = (int16_t)sum;
    for (;; v = word(s)) {
        const Code c = v >> 26 ? near_[v >> 22] : far_[v >> 16 & 1023];
        int l, m;
        if (__builtin_expect(c.level < END, 1)) {
            if (!c.len) return 0;
            at += c.run + 1;
            l = c.level;
            m = (int)(v << (c.len - 1)) >> 31;                        /* the sign, the last bit: 0 or -1 */
            s->at += c.len;
        } else if (c.level == END) { s->at += 2; break; }
        else {
            at += (int)(v >> 20 & 63) + 1;
            l = (int)(v << 12) >> 20;
            m = l >> 31;
            l = (l ^ m) - m;
            s->at += 24;
        }
        if (at > 63) return 0;
        l = l * scale[at] >> 3;
        if (l > 2047 - m) l = 2047 - m;
        l = (l ^ m) - m;
        b[turned[at]] = (int16_t)l;
        sum ^= l;
    }
    if (!(sum & 1)) b[63] ^= 1;                                       /* mismatch control (7.4.4) */
    transform(b, o, stride);
    return 1;
}

/* a macroblock's pixels: ITU-R BT.601, as the PS2's unit does it */
static void colours(const uint8_t *Y, const uint8_t *cb_, const uint8_t *cr_, uint32_t *out, int stride)
{
#if defined(__ARM_NEON) && !defined(SCAR_RMV_PLAIN)
    const int32x4_t half = vdupq_n_s32(128);
    for (int y = 0; y < 8; y++) {
        const int16x8_t cb = vreinterpretq_s16_u16(vsubl_u8(vld1_u8(cb_ + 8 * y), vdup_n_u8(128)));
        const int16x8_t cr = vreinterpretq_s16_u16(vsubl_u8(vld1_u8(cr_ + 8 * y), vdup_n_u8(128)));
        for (int h = 0; h < 2; h++) {
            const int16x4_t b4 = h ? vget_high_s16(cb) : vget_low_s16(cb), r4 = h ? vget_high_s16(cr) : vget_low_s16(cr);
            const int32x4_t r = vmlal_n_s16(half, r4, 409), g = vmlsl_n_s16(vmlsl_n_s16(half, b4, 100), r4, 208), b = vmlal_n_s16(half, b4, 516);
            const int32x4x2_t rr = vzipq_s32(r, r), gg = vzipq_s32(g, g), bb = vzipq_s32(b, b);
            for (int k = 0; k < 2; k++) {
                const int16x8_t l = vreinterpretq_s16_u16(vsubl_u8(vld1_u8(Y + (2 * y + k) * 16 + 8 * h), vdup_n_u8(16)));
                const int32x4_t l0 = vmull_n_s16(vget_low_s16(l), 298), l1 = vmull_n_s16(vget_high_s16(l), 298);
                uint8x8x4_t o;
                o.val[0] = vqmovn_u16(vcombine_u16(vqshrun_n_s32(vaddq_s32(l0, rr.val[0]), 8), vqshrun_n_s32(vaddq_s32(l1, rr.val[1]), 8)));
                o.val[1] = vqmovn_u16(vcombine_u16(vqshrun_n_s32(vaddq_s32(l0, gg.val[0]), 8), vqshrun_n_s32(vaddq_s32(l1, gg.val[1]), 8)));
                o.val[2] = vqmovn_u16(vcombine_u16(vqshrun_n_s32(vaddq_s32(l0, bb.val[0]), 8), vqshrun_n_s32(vaddq_s32(l1, bb.val[1]), 8)));
                o.val[3] = vdup_n_u8(0x80);
                vst4_u8((uint8_t *)(out + (2 * y + k) * stride + 8 * h), o);
            }
        }
    }
#else
    for (int y = 0; y < 16; y++) {
        uint32_t *o = out + y * stride;
        for (int x = 0; x < 16; x += 2) {
            const int cb = cb_[(y >> 1) * 8 + (x >> 1)] - 128, cr = cr_[(y >> 1) * 8 + (x >> 1)] - 128;
            const int r = 409 * cr + 128, g = -100 * cb - 208 * cr + 128, b = 516 * cb + 128;
            for (int k = 0; k < 2; k++) {
                const int l = 298 * (Y[y * 16 + x + k] - 16);
                o[x + k] = CLAMP((l + r) >> 8) | (uint32_t)CLAMP((l + g) >> 8) << 8 | (uint32_t)CLAMP((l + b) >> 8) << 16 | 0x80000000u;
            }
        }
    }
#endif
}

size_t scar_rmv_end(const uint8_t *p, size_t n)
{
    for (size_t k = 3; k < n;) {                                      /* k: where the code's last byte would be */
        const uint8_t v = p[k - 1];
        if (v > 1) k += 3;
        else if (v == 1 && p[k] == 0xB0 && !p[k - 2] && !p[k - 3]) return k + 1;
        else k++;
    }
    return 0;
}

size_t scar_rmv_picture(const uint8_t *p, size_t n, int w, int h, uint32_t *out, int stride)
{
    tables();
    if (n < 8 || p[0]) return 0;
    Bits s = {p, 8};
    int dc[3] = {128, 128, 128}, quant = 1;
    uint16_t scale[64];
    for (int k = 0; k < 64; k++) scale[k] = weight[zigzag[k]];
    uint8_t Y[256], C[2][64];
    for (int my = 0; my < h; my += 16)
        for (int mx = 0; mx < w; mx += 16) {
            if (s.at >> 3 >= n) return 0;
            uint32_t v = word(&s);
            if (mx || my) { if (!(v >> 31)) return 0; v <<= 1; s.at++; }      /* the next one, none left out */
            if (v >> 31) s.at++;
            else {
                v >>= 25;
                if (!(v & 32) || !(v & 31)) return 0;
                s.at += 7;
                if ((int)(v & 31) != quant) { quant = (int)(v & 31); for (int k = 0; k < 64; k++) scale[k] = (uint16_t)(weight[zigzag[k]] * quant); }
            }
            for (int k = 0; k < 4; k++) if (!block(&s, 0, &dc[0], scale, Y + (k & 1) * 8 + (k >> 1) * 128, 16)) return 0;
            for (int k = 0; k < 2; k++) if (!block(&s, 1, &dc[1 + k], scale, C[k], 8)) return 0;
            colours(Y, C[0], C[1], out + my * stride + mx, stride);
        }
    /* the end code: at the next byte, with any zeros before it */
    size_t at = (s.at + 7) >> 3;
    for (int k = 0; k < 16 && at + 4 <= n; k++, at++)
        if (!p[at] && !p[at + 1] && p[at + 2] == 1 && p[at + 3] == 0xB0) return at + 4;
    return 0;
}
