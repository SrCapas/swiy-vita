/* scar_vu.c - see scar_vu.h.
 *
 * Opcode numbers and the timing model agree with the PS2RC translator (ps2rc/vu/micro_gen_isa.py, micro_gen.py; PS2RC
 * licence 1.2, SandstoneDev), against which this interpreter can serve as a reference.
 *
 * VI hazards: a conditional branch issued in the cycle right after an integer operation (IADD.., MTIR, XTOP, the
 * address steps of LQI / SQI ..) compares the value from before it; results of the flag instructions (FMAND, FMEQ, FCAND,
 * FCGET ..) and of ILW (interlocked) are seen at once. JR / JALR always use the current value. */
#include <math.h>
#include <string.h>
#include "scar_gs.h"                                   /* scar_gfx_logf, SCAR_LOUD */
#include "scar_vu.h"

/* ---------------------------------------------------------------- FPU mode: truncate, denormals to zero */
#if defined(__SSE2__)
#include <xmmintrin.h>
static inline uint32_t fp_enter(void) { uint32_t o = _mm_getcsr(); _mm_setcsr((o & ~0x3Fu) | 0xFFC0u); return o; }
static inline void fp_leave(uint32_t o) { _mm_setcsr(o); }
#elif defined(__arm__)
static inline uint32_t fp_enter(void)
{
    uint32_t o;
    __asm__ volatile("vmrs %0, fpscr" : "=r"(o));
    __asm__ volatile("vmsr fpscr, %0" : : "r"((o & ~0x00C00000u) | 0x01C00000u) : "memory");
    return o;
}
static inline void fp_leave(uint32_t o) { __asm__ volatile("vmsr fpscr, %0" : : "r"(o) : "memory"); }
#else
#error "scar_vu.c: set truncation and flush-to-zero for this processor"
#endif

static inline float uf(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static inline uint32_t fu(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
#define FMAX_BITS 0x7F7FFFFFu

static inline uint32_t clampu(uint32_t x)
{
    uint32_t e = x & 0x7F800000u;
    if (!e) return x & 0x80000000u;
    return e == 0x7F800000u ? (x & 0x80000000u) | FMAX_BITS : x;
}
static inline float opf(uint32_t x) { return uf(clampu(x)); }

/* an FMAC result and its MAC flags (Z 1, S 0x10, U 0x100, O 0x1000, before the lane's shift) */
static inline uint32_t result(double d, uint32_t *fl)
{
    uint32_t sign = signbit(d) ? 0x80000000u : 0, f = sign ? 0x10 : 0;
    double a = fabs(d);
    if (a < 0x1p-126) {
        *fl = f | (a != 0 ? 0x101 : 1);
        return sign;
    }
    *fl = f;
    if (a >= 0x1p128) {
        *fl = f | 0x1000;
        return sign | FMAX_BITS;
    }
    return fu((float)d);
}

/* ---------------------------------------------------------------- decoding */
enum { U_NOP, U_ADD, U_SUB, U_MUL, U_MADD, U_MSUB, U_MAX, U_MINI, U_OPMULA, U_OPMSUB, U_ITOF, U_FTOI, U_ABS, U_CLIP, U_BAD };
enum { S_VF, S_BC, S_I, S_Q };
enum {
    L_NOP, L_BAD, L_LQ, L_SQ, L_ILW, L_ISW, L_IADDIU, L_ISUBIU, L_FCEQ, L_FCSET, L_FCAND, L_FCOR, L_FSEQ, L_FSSET, L_FSAND,
    L_FSOR, L_FMEQ, L_FMAND, L_FMOR, L_FCGET, L_B, L_BAL, L_JR, L_JALR, L_IBEQ, L_IBNE, L_IBLTZ, L_IBGTZ, L_IBLEZ, L_IBGEZ,
    L_IADD, L_ISUB, L_IADDI, L_IAND, L_IOR, L_MOVE, L_MR32, L_LQI, L_SQI, L_LQD, L_SQD, L_DIV, L_SQRT, L_RSQRT, L_WAITQ,
    L_MTIR, L_MFIR, L_ILWR, L_ISWR, L_RNEXT, L_RGET, L_RINIT, L_RXOR, L_MFP, L_XTOP, L_XITOP, L_XGKICK, L_ESADD, L_ERSADD,
    L_ELENG, L_ERLENG, L_EATANXY, L_EATANXZ, L_ESUM, L_ESQRT, L_ERSQRT, L_ERCPR, L_WAITP, L_ESIN, L_EATAN, L_EEXP, L_LOI
};
static const uint8_t lo7[0x30] = {
    [0x00] = L_LQ, [0x01] = L_SQ, [0x04] = L_ILW, [0x05] = L_ISW, [0x08] = L_IADDIU, [0x09] = L_ISUBIU, [0x10] = L_FCEQ,
    [0x11] = L_FCSET, [0x12] = L_FCAND, [0x13] = L_FCOR, [0x14] = L_FSEQ, [0x15] = L_FSSET, [0x16] = L_FSAND,
    [0x17] = L_FSOR, [0x18] = L_FMEQ, [0x1A] = L_FMAND, [0x1B] = L_FMOR, [0x1C] = L_FCGET, [0x20] = L_B, [0x21] = L_BAL,
    [0x24] = L_JR, [0x25] = L_JALR, [0x28] = L_IBEQ, [0x29] = L_IBNE, [0x2C] = L_IBLTZ, [0x2D] = L_IBGTZ, [0x2E] = L_IBLEZ,
    [0x2F] = L_IBGEZ};
static const uint8_t losp[128] = {
    [48] = L_MOVE, [49] = L_MR32, [52] = L_LQI, [53] = L_SQI, [54] = L_LQD, [55] = L_SQD, [56] = L_DIV, [57] = L_SQRT,
    [58] = L_RSQRT, [59] = L_WAITQ, [60] = L_MTIR, [61] = L_MFIR, [62] = L_ILWR, [63] = L_ISWR, [64] = L_RNEXT,
    [65] = L_RGET, [66] = L_RINIT, [67] = L_RXOR, [100] = L_MFP, [104] = L_XTOP, [105] = L_XITOP, [108] = L_XGKICK,
    [112] = L_ESADD, [113] = L_ERSADD, [114] = L_ELENG, [115] = L_ERLENG, [116] = L_EATANXY, [117] = L_EATANXZ,
    [118] = L_ESUM, [120] = L_ESQRT, [121] = L_ERSQRT, [122] = L_ERCPR, [123] = L_WAITP, [124] = L_ESIN, [125] = L_EATAN,
    [126] = L_EEXP};
/* what an instruction waits for / where its result goes */
enum { K_NONE, K_FDIV = 1, K_EFU = 2 };

static void add_read(ScarVuDec *d, int reg, int mask)
{
    if (!reg || !mask) return;
    d->rr[d->nr] = (uint8_t)reg;
    d->rm[d->nr++] = (uint8_t)mask;
}

static void decode_upper(ScarVuDec *d, uint32_t w)
{
    static const uint8_t bcop[7] = {U_ADD, U_SUB, U_MADD, U_MSUB, U_MAX, U_MINI, U_MUL};
    static const uint8_t sh[4] = {0, 4, 12, 15};
    int f = w & 63, op = U_BAD, src = S_VF;
    d->udest = w >> 21 & 15; d->ut = w >> 16 & 31; d->us = w >> 11 & 31; d->ud = w >> 6 & 31; d->ubc = w & 3;
    d->uacc = 0;
    if (f < 28) { op = bcop[f >> 2]; src = S_BC; }
    else if (f < 48) {
        static const uint8_t t[20][2] = {
            {U_MUL, S_Q}, {U_MAX, S_I}, {U_MUL, S_I}, {U_MINI, S_I}, {U_ADD, S_Q}, {U_MADD, S_Q}, {U_ADD, S_I}, {U_MADD, S_I},
            {U_SUB, S_Q}, {U_MSUB, S_Q}, {U_SUB, S_I}, {U_MSUB, S_I}, {U_ADD, S_VF}, {U_MADD, S_VF}, {U_MUL, S_VF},
            {U_MAX, S_VF}, {U_SUB, S_VF}, {U_MSUB, S_VF}, {U_OPMSUB, S_VF}, {U_MINI, S_VF}};
        op = t[f - 28][0]; src = t[f - 28][1];
    } else if (f >= 60) {
        int c = (w >> 6 & 31) << 2 | (w & 3);
        d->uacc = 1;
        if (c < 16) { op = bcop[c >> 2]; src = S_BC; }
        else if (c < 20) { op = U_ITOF; d->ushift = sh[c & 3]; }
        else if (c < 24) { op = U_FTOI; d->ushift = sh[c & 3]; }
        else if (c < 28) { op = U_MUL; src = S_BC; }
        else switch (c) {
        case 28: op = U_MUL; src = S_Q; break;
        case 29: op = U_ABS; break;
        case 30: op = U_MUL; src = S_I; break;
        case 31: op = U_CLIP; break;
        case 32: op = U_ADD; src = S_Q; break;
        case 33: op = U_MADD; src = S_Q; break;
        case 34: op = U_ADD; src = S_I; break;
        case 35: op = U_MADD; src = S_I; break;
        case 36: op = U_SUB; src = S_Q; break;
        case 37: op = U_MSUB; src = S_Q; break;
        case 38: op = U_SUB; src = S_I; break;
        case 39: op = U_MSUB; src = S_I; break;
        case 40: op = U_ADD; break;
        case 41: op = U_MADD; break;
        case 42: op = U_MUL; break;
        case 44: op = U_SUB; break;
        case 45: op = U_MSUB; break;
        case 46: op = U_OPMULA; break;
        case 47: op = U_NOP; break;
        }
    }
    d->uop = op; d->usrc = src;
    switch (op) {
    case U_NOP: case U_BAD: d->ud = 0; d->uacc = 1; break;
    case U_ITOF: case U_FTOI: case U_ABS:
        add_read(d, d->us, d->udest);
        d->ud = d->ut; d->uacc = 0;
        break;
    case U_CLIP: add_read(d, d->us, 14); add_read(d, d->ut, 1); break;
    case U_OPMULA: case U_OPMSUB: add_read(d, d->us, 14); add_read(d, d->ut, 14); d->udest = 14; break;
    default:
        add_read(d, d->us, d->udest);
        if (src == S_VF) add_read(d, d->ut, d->udest);
        else if (src == S_BC) add_read(d, d->ut, 8 >> d->ubc);
    }
}

static void decode_lower(ScarVuDec *d, uint32_t w)
{
    int op = 0, x = w & 0x7FF;
    d->ldest = w >> 21 & 15; d->lt = w >> 16 & 31; d->ls = w >> 11 & 31; d->ld = w >> 6 & 31;
    d->lfs = w >> 21 & 3; d->lft = w >> 23 & 3;
    d->lkind = K_NONE;
    if (w >> 31) {
        int f = w & 63;
        if (w >> 25 == 0x40) switch (f) {
        case 48: op = L_IADD; break;
        case 49: op = L_ISUB; break;
        case 50: op = L_IADDI; d->imm = (int32_t)(d->ld ^ 16) - 16; break;
        case 52: op = L_IAND; break;
        case 53: op = L_IOR; break;
        default: if (f >= 60) op = losp[(w >> 6 & 31) << 2 | (w & 3)];
        }
    } else if (w >> 25 < 0x30) op = lo7[w >> 25];
    if (!op) op = L_BAD;
    d->lop = op;
    int is = d->ls & 15, it = d->lt & 15, vs = d->ls, vt = d->lt, dm = d->ldest, a = 8 >> d->lfs, b = 8 >> d->lft;
    uint32_t vi = 0;
    switch (op) {
    case L_LQ: d->imm = (x ^ 0x400) - 0x400; vi = 1u << is; break;
    case L_SQ: d->imm = (x ^ 0x400) - 0x400; vi = 1u << it; add_read(d, vs, dm); break;
    case L_ILW: d->imm = (x ^ 0x400) - 0x400; vi = 1u << is; break;
    case L_ISW: d->imm = (x ^ 0x400) - 0x400; vi = 1u << is | 1u << it; break;
    case L_IADDIU: case L_ISUBIU: d->imm = (w >> 10 & 0x7800) | x; vi = 1u << is; break;
    case L_FCEQ: case L_FCSET: case L_FCAND: case L_FCOR: d->imm = w & 0xFFFFFF; break;
    case L_FSEQ: case L_FSSET: case L_FSAND: case L_FSOR: d->imm = (w >> 10 & 0x800) | x; break;
    case L_B: case L_BAL: d->imm = (x ^ 0x400) - 0x400; break;
    case L_IBEQ: case L_IBNE: d->imm = (x ^ 0x400) - 0x400; vi = 1u << is | 1u << it; break;
    case L_IBLTZ: case L_IBGTZ: case L_IBLEZ: case L_IBGEZ: d->imm = (x ^ 0x400) - 0x400; vi = 1u << is; break;
    case L_FMEQ: case L_FMAND: case L_FMOR: case L_JR: case L_JALR: case L_IADDI: case L_LQI: case L_LQD: case L_MFIR:
    case L_ILWR: case L_XGKICK: vi = 1u << is; break;
    case L_IADD: case L_ISUB: case L_IAND: case L_IOR: case L_ISWR: vi = 1u << is | 1u << it; break;
    case L_SQI: case L_SQD: vi = 1u << it; add_read(d, vs, dm); break;
    case L_MOVE: add_read(d, vs, dm); break;
    case L_MR32: add_read(d, vs, dm >> 1 | (dm & 1) << 3); break;
    case L_DIV: case L_RSQRT: d->lkind = K_FDIV; add_read(d, vs, a); add_read(d, vt, b); break;
    case L_SQRT: d->lkind = K_FDIV; add_read(d, vt, b); break;
    case L_WAITQ: d->lkind = K_FDIV; break;
    case L_WAITP: d->lkind = K_EFU; break;
    case L_MTIR: case L_RINIT: case L_RXOR: add_read(d, vs, a); break;
    case L_ESQRT: case L_ERSQRT: case L_ERCPR: case L_ESIN: case L_EATAN: case L_EEXP: d->lkind = K_EFU; add_read(d, vs, a); break;
    case L_ESADD: case L_ERSADD: case L_ELENG: case L_ERLENG: d->lkind = K_EFU; add_read(d, vs, 14); break;
    case L_EATANXY: d->lkind = K_EFU; add_read(d, vs, 12); break;
    case L_EATANXZ: d->lkind = K_EFU; add_read(d, vs, 10); break;
    case L_ESUM: d->lkind = K_EFU; add_read(d, vs, 15); break;
    }
    d->vird = (uint16_t)(vi & 0xFFFE);
}

static const ScarVuDec *decode(ScarVu *vu, uint32_t pc)
{
    ScarVuDec *d = &vu->dec[pc];
    uint32_t w[2];
    memcpy(w, vu->micro + 8 * pc, 8);
    if (d->valid && d->lower == w[0] && d->upper == w[1]) return d;    /* micro memory may change under us */
    memset(d, 0, sizeof *d);
    d->valid = 1; d->lower = w[0]; d->upper = w[1];
    decode_upper(d, w[1]);
    if (w[1] >> 31) d->lop = L_LOI; else decode_lower(d, w[0]);
    if (d->uop == U_BAD)
        SCAR_LOUD(vu->bad_op, "VU%d: undefined upper instruction %08x at %03x - as NOP\n", vu->unit, w[1], pc);
    if (d->lop == L_BAD)
        SCAR_LOUD(vu->bad_op, "VU%d: undefined lower instruction %08x at %03x - as NOP\n", vu->unit, w[0], pc);
    return d;
}

/* ---------------------------------------------------------------- registers, window */
void scar_vu_init(ScarVu *vu, int unit, uint8_t *micro, uint32_t micro_size, uint8_t *mem, uint32_t mem_size)
{
    memset(vu, 0, sizeof *vu);
    vu->unit = unit;
    vu->micro = micro; vu->micro_size = micro_size;
    vu->mem = mem; vu->mem_size = mem_size;
    vu->r = &vu->own;
    vu->own.vf[0][3] = 0x3F800000u;
    vu->own.vi[VUR_R] = 0x3F800000u;
    vu->limit = 1u << 25;                              /* a real program of this game takes about 211,000 */
}

uint32_t scar_vu_window_read(const ScarVu *vu, uint32_t off)
{
    uint32_t n = off >> 4 & 63, k = off >> 2 & 3;
    if (n < 32) return n ? vu->r->vf[n][k] : k == 3 ? 0x3F800000u : 0;
    return k || n == 32 ? 0 : vu->r->vi[n - 32];
}

void scar_vu_window_write(ScarVu *vu, uint32_t off, uint32_t x)
{
    uint32_t n = off >> 4 & 63, k = off >> 2 & 3;
    if (n < 32) { if (n) vu->r->vf[n][k] = x; }
    else if (!k && n > 32) vu->r->vi[n - 32] = n < 48 ? x & 0xFFFF : n == 32 + VUR_R ? 0x3F800000u | (x & 0x7FFFFF) : x;
}

/* data memory: quadword q, lane k. VU0's addresses with bit 0x400 reach VU1's registers */
static uint32_t ld(ScarVu *vu, uint32_t q, int k)
{
    uint32_t v;
    if (vu->unit == 0 && (q & 0x400)) {
        if (vu->vu1) return scar_vu_window_read(vu->vu1, (q & 63) * 16 + 4 * k);
        SCAR_LOUD(vu->bad_window, "VU0: data address in VU1's register window, but no VU1 is connected - reads 0\n");
        return 0;
    }
    memcpy(&v, vu->mem + ((q * 16) & (vu->mem_size - 1)) + 4 * k, 4);
    return v;
}
static void st(ScarVu *vu, uint32_t q, int k, uint32_t v)
{
    if (vu->unit == 0 && (q & 0x400)) {
        if (vu->vu1) scar_vu_window_write(vu->vu1, (q & 63) * 16 + 4 * k, v);
        else SCAR_LOUD(vu->bad_window, "VU0: data address in VU1's register window, but no VU1 is connected - write lost\n");
        return;
    }
    memcpy(vu->mem + ((q * 16) & (vu->mem_size - 1)) + 4 * k, &v, 4);
}

/* ---------------------------------------------------------------- pipelines */
enum { F_MAC, F_CLIP, F_FSSET };

static inline void fl_push(ScarVu *vu, uint64_t at, int kind, uint32_t v)
{
    vu->fl[vu->fl_h & 15].at = at;
    vu->fl[vu->fl_h & 15].kind = (uint8_t)kind;
    vu->fl[vu->fl_h++ & 15].v = v;
}

static void retire(ScarVu *vu, uint64_t t)
{
    uint32_t *vi = vu->r->vi;
    while (vu->fl_t != vu->fl_h && vu->fl[vu->fl_t & 15].at <= t) {
        uint32_t v = vu->fl[vu->fl_t & 15].v;
        switch (vu->fl[vu->fl_t++ & 15].kind) {
        case F_MAC: {
            uint32_t n = (v & 0xF ? 1 : 0) | (v & 0xF0 ? 2 : 0) | (v & 0xF00 ? 4 : 0) | (v & 0xF000 ? 8 : 0);
            vi[VUR_MAC] = v;
            vi[VUR_STATUS] = (vi[VUR_STATUS] & ~0xFu) | n | n << 6;
            break;
        }
        case F_CLIP: vi[VUR_CLIP] = v; break;
        case F_FSSET: vi[VUR_STATUS] = (vi[VUR_STATUS] & 0x3F) | (v & 0xFC0); break;
        }
    }
    if (vu->q_busy && vu->q_ready <= t) {
        vu->q_busy = 0;
        vi[VUR_Q] = vu->q_next;
        vi[VUR_STATUS] = (vi[VUR_STATUS] & ~0x30u) | vu->q_flags | vu->q_flags << 6;
    }
    if (vu->p_busy && vu->p_ready <= t) {
        vu->p_busy = 0;
        vi[VUR_P] = vu->p_next;
    }
}

/* ---------------------------------------------------------------- the EFU */
static double atan_series(double x)                    /* the EFU's polynomial on (x - 1) / (x + 1), plus pi / 4 */
{
    static const float k[8] = {0.999999344348907f, -0.333298563957214f, 0.199465364217758f, -0.139085338f,
                               0.096420042216778f, -0.055909886956215f, 0.021861229091883f, -0.004054057877511f};
    double t = (x - 1) / (x + 1), p = t, s = 0;
    for (int i = 0; i < 8; i++, p *= t * t) s += k[i] * p;
    return s + 0.785398185253143;
}

static uint32_t efu(int op, const uint32_t *s, int fsf, int *lat)
{
    double x = opf(s[0]), y = opf(s[1]), z = opf(s[2]), w = opf(s[3]), a = opf(s[fsf]), r = 0;
    uint32_t fl;
    switch (op) {
    case L_ESADD: r = x * x + y * y + z * z; *lat = 11; break;
    case L_ERSADD: r = 1 / (x * x + y * y + z * z); *lat = 18; break;
    case L_ELENG: r = sqrt(x * x + y * y + z * z); *lat = 18; break;
    case L_ERLENG: r = 1 / sqrt(x * x + y * y + z * z); *lat = 24; break;
    case L_EATANXY: r = atan_series(y / x); *lat = 54; break;
    case L_EATANXZ: r = atan_series(z / x); *lat = 54; break;
    case L_ESUM: r = x + y + z + w; *lat = 12; break;
    case L_ESQRT: r = sqrt(fabs(a)); *lat = 12; break;
    case L_ERSQRT: r = 1 / sqrt(fabs(a)); *lat = 18; break;
    case L_ERCPR: r = 1 / a; *lat = 12; break;
    case L_ESIN: {
        double q = a * a;
        r = a * (1 + q * (-0.166666567325592 + q * (0.008333025500178 + q * (-0.000198074136279 + q * 0.000002601886990))));
        *lat = 29;
        break;
    }
    case L_EATAN: r = atan_series(a); *lat = 54; break;
    case L_EEXP: {                                     /* e^-x as 1 / polynomial^4 */
        static const double k[6] = {0.249998688697815, 0.031257584691048, 0.002591371303424, 0.000171562001924,
                                    0.000005430199963, 0.000000690600018};
        double p = 1, m = a;
        for (int i = 0; i < 6; i++, m *= a) p += k[i] * m;
        p *= p;
        r = 1 / (p * p);
        *lat = 44;
        break;
    }
    }
    if (r != r) return FMAX_BITS;
    return result(r, &fl);
}

/* ---------------------------------------------------------------- execution */
static inline uint32_t umax(uint32_t a, uint32_t b)
{
    int32_t x = (int32_t)a, y = (int32_t)b;
    return (uint32_t)(x < 0 && y < 0 ? (x < y ? x : y) : (x > y ? x : y));
}
static inline uint32_t umin(uint32_t a, uint32_t b)
{
    int32_t x = (int32_t)a, y = (int32_t)b;
    return (uint32_t)(x < 0 && y < 0 ? (x > y ? x : y) : (x < y ? x : y));
}
static uint32_t ftoi(uint32_t x, int n)
{
    float f = opf(x) * (float)(1 << n);
    if (f >= 2147483648.0f) return 0x7FFFFFFFu;
    if (f <= -2147483648.0f) return 0x80000000u;
    return (uint32_t)(int32_t)f;
}

/* the upper instruction's result lanes into o; *mac = its MAC flags when it sets them (returns 1) */
static int upper(const ScarVu *vu, const ScarVuDec *d, uint32_t o[4], uint32_t *mac)
{
    const ScarVuRegs *r = vu->r;
    const uint32_t *s = r->vf[d->us], *t = r->vf[d->ut];
    uint32_t tb[4], m = 0, fl;
    if (d->usrc != S_VF) {
        tb[0] = d->usrc == S_BC ? t[d->ubc] : r->vi[d->usrc == S_I ? VUR_I : VUR_Q];
        tb[1] = tb[2] = tb[3] = tb[0];
        t = tb;
    }
#define LANES for (int k = 0; k < 4; k++) if (d->udest & (8 >> k))
    switch (d->uop) {
    case U_ADD: LANES { o[k] = result((double)opf(s[k]) + opf(t[k]), &fl); m |= fl << (3 - k); } break;
    case U_SUB: LANES { o[k] = result((double)opf(s[k]) - opf(t[k]), &fl); m |= fl << (3 - k); } break;
    case U_MUL: LANES { o[k] = result((double)opf(s[k]) * opf(t[k]), &fl); m |= fl << (3 - k); } break;
    case U_MADD: LANES { float p = opf(s[k]) * opf(t[k]); o[k] = result((double)opf(r->acc[k]) + p, &fl); m |= fl << (3 - k); } break;
    case U_MSUB: LANES { float p = opf(s[k]) * opf(t[k]); o[k] = result((double)opf(r->acc[k]) - p, &fl); m |= fl << (3 - k); } break;
    case U_OPMULA: case U_OPMSUB:
        for (int k = 0; k < 3; k++) {
            float a = opf(s[(k + 1) % 3]), b = opf(t[(k + 2) % 3]);
            if (d->uop == U_OPMULA) o[k] = result((double)a * b, &fl);
            else { float p = a * b; o[k] = result((double)opf(r->acc[k]) - p, &fl); }
            m |= fl << (3 - k);
        }
        m |= vu->run_mac & 0x1111;                     /* W's flags stay as the previous FMAC left them */
        break;
    case U_MAX: LANES o[k] = umax(s[k], t[k]); return 0;
    case U_MINI: LANES o[k] = umin(s[k], t[k]); return 0;
    case U_ITOF: LANES o[k] = fu((float)(int32_t)s[k] * (1.0f / (float)(1 << d->ushift))); return 0;
    case U_FTOI: LANES o[k] = ftoi(s[k], d->ushift); return 0;
    case U_ABS: LANES o[k] = s[k] & 0x7FFFFFFFu; return 0;
    default: return 0;
    }
    *mac = m;
    return 1;
}

static uint32_t clip_bits(const uint32_t *s, uint32_t w)
{
    uint32_t a = w & 0x7F800000u ? w & 0x7FFFFFFFu : 0x007FFFFFu, r = 0;
    for (int k = 0; k < 3; k++)
        if ((s[k] & 0x7FFFFFFFu) > a) r |= (s[k] >> 31 ? 2u : 1u) << (2 * k);
    return r;
}

static inline void vi_flag(ScarVu *vu, int n, uint32_t v)          /* seen at once, by branches too */
{
    if (!n) return;
    vu->r->vi[n] = v & 0xFFFF;
    vu->vi_cyc[n] = 0;
    vu->vi_ready[n] = 0;
}
static inline void vi_alu(ScarVu *vu, int n, uint32_t v)
{
    if (!n) return;
    vu->vi_old[n] = (uint16_t)vu->r->vi[n];
    vu->vi_cyc[n] = vu->cyc;
    vu->vi_ready[n] = 0;
    vu->r->vi[n] = v & 0xFFFF;
}
static inline int32_t vi_branch(const ScarVu *vu, int n)
{
    if (vu->vi_cyc[n] && vu->vi_cyc[n] + 1 == vu->cyc) return (int16_t)vu->vi_old[n];
    return (int16_t)vu->r->vi[n];
}

static void kick(ScarVu *vu, uint32_t qw, uint32_t host)
{
    vu->kicks++;
    if (!vu->xgkick || vu->unit == 0) {
        SCAR_LOUD(vu->bad_kick, "VU%d: XGKICK with nothing connected to PATH1 - packet lost\n", vu->unit);
        return;
    }
    uint32_t mine;
#if defined(__SSE2__)
    mine = _mm_getcsr();
#else
    __asm__ volatile("vmrs %0, fpscr" : "=r"(mine));
#endif
    fp_leave(host);
    vu->xgkick(vu->user, vu, qw);
    fp_leave(mine);
}

static __attribute__((noinline)) int run(ScarVu *vu, uint32_t pc, uint32_t host)
{
    ScarVuRegs *r = vu->r;
    const uint32_t pmask = vu->micro_size / 8 - 1;
    uint32_t npc, kick_qw = 0;
    int ending = 0, kick_st = 0, ret = SCAR_VU_END;
    uint64_t steps = 0;
    pc &= pmask;
    npc = (pc + 1) & pmask;
    r->vf[0][0] = r->vf[0][1] = r->vf[0][2] = 0; r->vf[0][3] = 0x3F800000u;
    r->vi[0] = 0;
    vu->run_mac = r->vi[VUR_MAC];
    vu->run_clip = r->vi[VUR_CLIP];
    vu->cyc += 64;                                     /* nothing of an earlier run is still on its way */
    for (;;) {
        const ScarVuDec *d = decode(vu, pc);
        const uint32_t here = pc, up = d->upper;
        uint32_t uo[4], mac = 0;
        /* 1. issue: wait for operands and units */
        uint64_t t = ++vu->cyc;
        for (int i = 0; i < d->nr; i++) {
            const uint64_t *rd = vu->vf_ready[d->rr[i]];
            for (int k = 0; k < 4; k++) if ((d->rm[i] & (8 >> k)) && rd[k] > t) t = rd[k];
        }
        for (uint32_t m = d->vird; m; m &= m - 1) {
            int n = __builtin_ctz(m);
            if (vu->vi_ready[n] > t) t = vu->vi_ready[n];
        }
        if (d->lkind == K_FDIV && vu->q_busy && vu->q_ready > t) t = vu->q_ready;
        if (d->lkind == K_EFU && vu->p_busy && vu->p_ready > t) t = vu->p_ready;
        vu->stall_cycles += t - vu->cyc;
        vu->cyc = t;
        if (vu->fl_t != vu->fl_h || vu->q_busy || vu->p_busy) retire(vu, t);
        /* 2. the upper instruction reads its operands (written back after the lower one has read its own) */
        int sets_mac = d->uop != U_NOP && upper(vu, d, uo, &mac);
        uint32_t clipj = d->uop == U_CLIP ? clip_bits(r->vf[d->us], r->vf[d->ut][3]) : 0;
        int ureg = d->uacc ? 0 : d->ud;                /* a lower write to the same VF is dropped */
        /* 3. the lower instruction */
        pc = npc;
        npc = (npc + 1) & pmask;
        const uint32_t *s = r->vf[d->ls];
        const int is = d->ls & 15, it = d->lt & 15, id = d->ld & 15;
        const uint32_t vs = r->vi[is] & 0xFFFF, vt = r->vi[it] & 0xFFFF;
        uint32_t lo[4];
        int lw = 0;                                    /* VF lanes written through the FMAC pipe */
        uint32_t qa;
#define LMASK(k) (d->ldest & (8 >> (k)))
        switch (d->lop) {
        case L_NOP: case L_BAD: break;
        case L_LOI: break;                             /* below: the upper one of this pair saw the old I */
        case L_LQ: qa = vs + d->imm; goto load;
        case L_LQI: qa = vs; vi_alu(vu, is, vs + 1); goto load;
        case L_LQD: qa = vs - 1; vi_alu(vu, is, vs - 1); goto load;
        load:
            for (int k = 0; k < 4; k++) if (LMASK(k)) lo[k] = ld(vu, qa, k);
            lw = 1;
            break;
        case L_SQ: qa = vt + d->imm; goto store;
        case L_SQI: qa = vt; vi_alu(vu, it, vt + 1); goto store;
        case L_SQD: qa = vt - 1; vi_alu(vu, it, vt - 1); goto store;
        store:
            for (int k = 0; k < 4; k++) if (LMASK(k)) st(vu, qa, k, s[k]);
            break;
        case L_ILW: case L_ILWR:
            qa = vs + (d->lop == L_ILW ? d->imm : 0);
            for (int k = 0; k < 4; k++) if (LMASK(k)) { vi_flag(vu, it, ld(vu, qa, k)); vu->vi_ready[it] = t + 4; }
            break;
        case L_ISW: case L_ISWR:
            qa = vs + (d->lop == L_ISW ? d->imm : 0);
            for (int k = 0; k < 4; k++) if (LMASK(k)) st(vu, qa, k, vt);
            break;
        case L_IADDIU: vi_alu(vu, it, vs + d->imm); break;
        case L_ISUBIU: vi_alu(vu, it, vs - d->imm); break;
        case L_IADDI: vi_alu(vu, it, vs + d->imm); break;
        case L_IADD: vi_alu(vu, id, vs + vt); break;
        case L_ISUB: vi_alu(vu, id, vs - vt); break;
        case L_IAND: vi_alu(vu, id, vs & vt); break;
        case L_IOR: vi_alu(vu, id, vs | vt); break;
        case L_FCEQ: vi_flag(vu, 1, (r->vi[VUR_CLIP] & 0xFFFFFF) == (uint32_t)d->imm); break;
        case L_FCAND: vi_flag(vu, 1, (r->vi[VUR_CLIP] & d->imm) != 0); break;
        case L_FCOR: vi_flag(vu, 1, ((r->vi[VUR_CLIP] | d->imm) & 0xFFFFFF) == 0xFFFFFF); break;
        case L_FCGET: vi_flag(vu, it, r->vi[VUR_CLIP] & 0xFFF); break;
        case L_FCSET:
            if (d->uop != U_CLIP) { vu->run_clip = d->imm; fl_push(vu, t + 4, F_CLIP, d->imm); }
            break;
        case L_FSEQ: vi_flag(vu, it, (r->vi[VUR_STATUS] & 0xFFF) == (uint32_t)d->imm); break;
        case L_FSAND: vi_flag(vu, it, r->vi[VUR_STATUS] & d->imm); break;
        case L_FSOR: vi_flag(vu, it, (r->vi[VUR_STATUS] & 0xFFF) | d->imm); break;
        case L_FSSET: fl_push(vu, t + 4, F_FSSET, d->imm); break;
        case L_FMEQ: vi_flag(vu, it, (r->vi[VUR_MAC] & 0xFFFF) == vs); break;
        case L_FMAND: vi_flag(vu, it, r->vi[VUR_MAC] & vs); break;
        case L_FMOR: vi_flag(vu, it, r->vi[VUR_MAC] | vs); break;
        case L_BAL: vi_alu(vu, it, here + 2); /* fall through */
        case L_B: npc = (here + 1 + d->imm) & pmask; break;
        case L_JALR: vi_alu(vu, it, here + 2); /* fall through */
        case L_JR: npc = vs & pmask; break;
        case L_IBEQ: if (vi_branch(vu, is) == vi_branch(vu, it)) npc = (here + 1 + d->imm) & pmask; break;
        case L_IBNE: if (vi_branch(vu, is) != vi_branch(vu, it)) npc = (here + 1 + d->imm) & pmask; break;
        case L_IBLTZ: if (vi_branch(vu, is) < 0) npc = (here + 1 + d->imm) & pmask; break;
        case L_IBGTZ: if (vi_branch(vu, is) > 0) npc = (here + 1 + d->imm) & pmask; break;
        case L_IBLEZ: if (vi_branch(vu, is) <= 0) npc = (here + 1 + d->imm) & pmask; break;
        case L_IBGEZ: if (vi_branch(vu, is) >= 0) npc = (here + 1 + d->imm) & pmask; break;
        case L_MOVE: memcpy(lo, s, 16); lw = 1; break;
        case L_MR32: for (int k = 0; k < 4; k++) lo[k] = s[(k + 1) & 3]; lw = 1; break;
        case L_MFIR: lo[0] = lo[1] = lo[2] = lo[3] = (uint32_t)(int32_t)(int16_t)vs; lw = 1; break;
        case L_MFP: lo[0] = lo[1] = lo[2] = lo[3] = r->vi[VUR_P]; lw = 1; break;
        case L_MTIR: vi_alu(vu, it, s[d->lfs]); break;
        case L_RINIT: r->vi[VUR_R] = 0x3F800000u | (s[d->lfs] & 0x7FFFFF); break;
        case L_RXOR: r->vi[VUR_R] = 0x3F800000u | ((r->vi[VUR_R] ^ s[d->lfs]) & 0x7FFFFF); break;
        case L_RNEXT: {
            uint32_t x = r->vi[VUR_R];
            r->vi[VUR_R] = (((x << 1) ^ (x >> 4 & 1) ^ (x >> 22 & 1)) & 0x7FFFFF) | 0x3F800000u;
        } /* fall through */
        case L_RGET: lo[0] = lo[1] = lo[2] = lo[3] = r->vi[VUR_R]; lw = 1; break;
        case L_DIV: case L_SQRT: case L_RSQRT: {
            uint32_t a = clampu(s[d->lfs]), b = clampu(r->vf[d->lt][d->lft]), fl;
            vu->q_flags = 0;
            if (d->lop == L_SQRT) {
                if (b >> 31 && b << 1) vu->q_flags = 0x10;
                vu->q_next = fu(sqrtf(uf(b & 0x7FFFFFFFu)));
            } else if (!(b << 1)) {                    /* by zero: PS2RC's (PCSX2 recompiler's) signs */
                vu->q_flags = a << 1 ? 0x20 : 0x10;
                vu->q_next = ((d->lop == L_DIV ? a ^ b : a) & 0x80000000u) | FMAX_BITS;
            } else if (d->lop == L_DIV) vu->q_next = result((double)uf(a) / uf(b), &fl);
            else {
                if (b >> 31) vu->q_flags = 0x10;
                vu->q_next = result((double)uf(a) / sqrtf(uf(b & 0x7FFFFFFFu)), &fl);
            }
            vu->q_busy = 1;
            vu->q_ready = t + (d->lop == L_RSQRT ? 13 : 7);
            break;
        }
        case L_WAITQ: case L_WAITP: break;             /* the whole pair has waited in step 1 */
        case L_XTOP: vi_alu(vu, it, vu->top); break;
        case L_XITOP: vi_alu(vu, it, vu->itop); break;
        case L_XGKICK:                                 /* taken after the next instruction, whose stores it still sees */
            if (kick_st) kick(vu, kick_qw, host);
            kick_qw = vs & (vu->mem_size / 16 - 1);
            kick_st = 1;
            break;
        default: {                                     /* the EFU */
            int lat = 0;
            vu->p_next = efu(d->lop, s, d->lfs, &lat);
            vu->p_busy = 1;
            vu->p_ready = t + lat;
        }
        }
        /* 4. write back: lower, then upper */
        if (lw && d->lt && d->lt != ureg)
            for (int k = 0; k < 4; k++) if (LMASK(k)) { r->vf[d->lt][k] = lo[k]; vu->vf_ready[d->lt][k] = t + 4; }
        switch (d->uop) {
        case U_NOP: case U_BAD: break;
        case U_CLIP:
            vu->run_clip = ((vu->run_clip << 6) | clipj) & 0xFFFFFF;
            fl_push(vu, t + 4, F_CLIP, vu->run_clip);
            break;
        case U_OPMULA: r->acc[0] = uo[0]; r->acc[1] = uo[1]; r->acc[2] = uo[2]; break;
        default:
            if (d->uacc) { for (int k = 0; k < 4; k++) if (d->udest & (8 >> k)) r->acc[k] = uo[k]; }
            else if (ureg)
                for (int k = 0; k < 4; k++) if (d->udest & (8 >> k)) { r->vf[ureg][k] = uo[k]; vu->vf_ready[ureg][k] = t + 4; }
        }
        if (sets_mac) { vu->run_mac = mac; fl_push(vu, t + 4, F_MAC, mac); }
        if (d->lop == L_LOI) r->vi[VUR_I] = d->lower;
        if (kick_st && kick_st++ == 2) { kick(vu, kick_qw, host); kick_st = 0; }
        /* 5. the end */
        steps++;
        if (ending) break;
        if (up & 0x40000000u) ending = 1;
        if ((up & 0x10000000u) && vu->de) { ret = SCAR_VU_DBIT; break; }
        if ((up & 0x08000000u) && vu->te) { ret = SCAR_VU_TBIT; break; }
        if (steps >= vu->limit) {
            vu->runaway++;
            scar_gfx_logf("VU%d RUNAWAY: stopped at %03x after %llu instructions (number %llu)\n", vu->unit, pc,
                          (unsigned long long)steps, (unsigned long long)vu->runaway);
            ret = SCAR_VU_RUNAWAY;
            break;
        }
    }
    if (kick_st) kick(vu, kick_qw, host);
    retire(vu, ~0ull);
    r->vi[VUR_TPC] = pc;
    vu->steps += steps;
    if (steps > vu->max_steps) vu->max_steps = steps;
    return ret;
}

int scar_vu_run(ScarVu *vu, int pc)
{
    vu->runs++;
    uint32_t host = fp_enter();
    int ret = run(vu, pc < 0 ? vu->r->vi[VUR_TPC] : (uint32_t)pc, host);
    fp_leave(host);
    return ret;
}

void scar_vu_report(const ScarVu *vu)
{
#define U(x) (unsigned long long)(x)
    scar_gfx_logf("VU%d: %llu runs, %llu instruction pairs (longest run %llu), %llu stall cycles, %llu XGKICK\n", vu->unit,
                  U(vu->runs), U(vu->steps), U(vu->max_steps), U(vu->stall_cycles), U(vu->kicks));
    if (vu->runaway | vu->bad_op | vu->bad_kick | vu->bad_window)
        scar_gfx_logf("VU%d PROBLEMS: runaways %llu, undefined instructions %llu, XGKICK lost %llu, VU1 window without VU1 "
                      "%llu\n", vu->unit, U(vu->runaway), U(vu->bad_op), U(vu->bad_kick), U(vu->bad_window));
#undef U
}
