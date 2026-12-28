/* scar_gs.c - see scar_gs.h.
 *
 * Choices where the documents leave room (all covered by tests/gfx):
 *  - a pixel is covered when its integer position lies in the primitive, left / top edges included, right / bottom not;
 *  - colours, fog and UV are interpolated exactly in integers and truncated; Z and STQ in double precision;
 *  - lines step along the longer axis, half-open like the other primitives; points go to the nearest pixel;
 *  - AA1 has no effect on coverage (counted as unsupported; alpha blending stays as ABE says). */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "scar_gs.h"

static void log_stderr(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}
void (*scar_gfx_logf)(const char *fmt, ...) = log_stderr;

#define BITS(v, lo, n) ((uint32_t)(((v) >> (lo)) & ((1ull << (n)) - 1)))

/* ================================================================ local memory
   Tables from ff12_gs.c (ffxii-vita pack, PS2RC licence, Handsome-B). The Z formats use the same columns with the
   page's blocks exchanged by halves of halves: block number XOR 24. */
static const uint8_t bt32[4][8] = {{0, 1, 4, 5, 16, 17, 20, 21}, {2, 3, 6, 7, 18, 19, 22, 23},
                                   {8, 9, 12, 13, 24, 25, 28, 29}, {10, 11, 14, 15, 26, 27, 30, 31}};
static const uint8_t ct32[8][8] = {{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15},
                                   {16, 17, 20, 21, 24, 25, 28, 29}, {18, 19, 22, 23, 26, 27, 30, 31},
                                   {32, 33, 36, 37, 40, 41, 44, 45}, {34, 35, 38, 39, 42, 43, 46, 47},
                                   {48, 49, 52, 53, 56, 57, 60, 61}, {50, 51, 54, 55, 58, 59, 62, 63}};
static const uint8_t bt16[8][4] = {{0, 2, 8, 10}, {1, 3, 9, 11}, {4, 6, 12, 14}, {5, 7, 13, 15},
                                   {16, 18, 24, 26}, {17, 19, 25, 27}, {20, 22, 28, 30}, {21, 23, 29, 31}};
static const uint8_t bt16s[8][4] = {{0, 2, 16, 18}, {1, 3, 17, 19}, {8, 10, 24, 26}, {9, 11, 25, 27},
                                    {4, 6, 20, 22}, {5, 7, 21, 23}, {12, 14, 28, 30}, {13, 15, 29, 31}};
static const uint8_t ct16[8][16] = {
    {0, 2, 8, 10, 16, 18, 24, 26, 1, 3, 9, 11, 17, 19, 25, 27},
    {4, 6, 12, 14, 20, 22, 28, 30, 5, 7, 13, 15, 21, 23, 29, 31},
    {32, 34, 40, 42, 48, 50, 56, 58, 33, 35, 41, 43, 49, 51, 57, 59},
    {36, 38, 44, 46, 52, 54, 60, 62, 37, 39, 45, 47, 53, 55, 61, 63},
    {64, 66, 72, 74, 80, 82, 88, 90, 65, 67, 73, 75, 81, 83, 89, 91},
    {68, 70, 76, 78, 84, 86, 92, 94, 69, 71, 77, 79, 85, 87, 93, 95},
    {96, 98, 104, 106, 112, 114, 120, 122, 97, 99, 105, 107, 113, 115, 121, 123},
    {100, 102, 108, 110, 116, 118, 124, 126, 101, 103, 109, 111, 117, 119, 125, 127}};
/* the 8- and 4-bit columns: rows 0-7; rows 8-15 are these + half a block */
static const uint8_t ct8[8][16] = {
    {0, 4, 16, 20, 32, 36, 48, 52, 2, 6, 18, 22, 34, 38, 50, 54},
    {8, 12, 24, 28, 40, 44, 56, 60, 10, 14, 26, 30, 42, 46, 58, 62},
    {33, 37, 49, 53, 1, 5, 17, 21, 35, 39, 51, 55, 3, 7, 19, 23},
    {41, 45, 57, 61, 9, 13, 25, 29, 43, 47, 59, 63, 11, 15, 27, 31},
    {96, 100, 112, 116, 64, 68, 80, 84, 98, 102, 114, 118, 66, 70, 82, 86},
    {104, 108, 120, 124, 72, 76, 88, 92, 106, 110, 122, 126, 74, 78, 90, 94},
    {65, 69, 81, 85, 97, 101, 113, 117, 67, 71, 83, 87, 99, 103, 115, 119},
    {73, 77, 89, 93, 105, 109, 121, 125, 75, 79, 91, 95, 107, 111, 123, 127}};
static const uint8_t ct4[8][32] = {
    {0, 8, 32, 40, 64, 72, 96, 104, 2, 10, 34, 42, 66, 74, 98, 106, 4, 12, 36, 44, 68, 76, 100, 108, 6, 14, 38, 46,
     70, 78, 102, 110},
    {16, 24, 48, 56, 80, 88, 112, 120, 18, 26, 50, 58, 82, 90, 114, 122, 20, 28, 52, 60, 84, 92, 116, 124, 22, 30,
     54, 62, 86, 94, 118, 126},
    {65, 73, 97, 105, 1, 9, 33, 41, 67, 75, 99, 107, 3, 11, 35, 43, 69, 77, 101, 109, 5, 13, 37, 45, 71, 79, 103,
     111, 7, 15, 39, 47},
    {81, 89, 113, 121, 17, 25, 49, 57, 83, 91, 115, 123, 19, 27, 51, 59, 85, 93, 117, 125, 21, 29, 53, 61, 87, 95,
     119, 127, 23, 31, 55, 63},
    {192, 200, 224, 232, 128, 136, 160, 168, 194, 202, 226, 234, 130, 138, 162, 170, 196, 204, 228, 236, 132, 140,
     164, 172, 198, 206, 230, 238, 134, 142, 166, 174},
    {208, 216, 240, 248, 144, 152, 176, 184, 210, 218, 242, 250, 146, 154, 178, 186, 212, 220, 244, 252, 148, 156,
     180, 188, 214, 222, 246, 254, 150, 158, 182, 190},
    {129, 137, 161, 169, 193, 201, 225, 233, 131, 139, 163, 171, 195, 203, 227, 235, 133, 141, 165, 173, 197, 205,
     229, 237, 135, 143, 167, 175, 199, 207, 231, 239},
    {145, 153, 177, 185, 209, 217, 241, 249, 147, 155, 179, 187, 211, 219, 243, 251, 149, 157, 181, 189, 213, 221,
     245, 253, 151, 159, 183, 191, 215, 223, 247, 255}};

static inline uint32_t addr32(uint32_t bp, uint32_t bw, uint32_t x, uint32_t y, uint32_t zx)
{
    uint32_t page = (y >> 5) * bw + (x >> 6);
    return ((bp + page * 32 + (bt32[(y >> 3) & 3][(x >> 3) & 7] ^ zx)) * 64 + ct32[y & 7][x & 7]) & 0xFFFFFu;
}
static inline uint32_t addr16(uint32_t bp, uint32_t bw, uint32_t x, uint32_t y, const uint8_t bt[8][4], uint32_t zx)
{
    uint32_t page = (y >> 6) * bw + (x >> 6);
    return ((bp + page * 32 + (bt[(y >> 3) & 7][(x >> 4) & 3] ^ zx)) * 128 + ct16[y & 7][x & 15]) & 0x1FFFFFu;
}
static inline uint32_t addr8(uint32_t bp, uint32_t bw, uint32_t x, uint32_t y)
{
    uint32_t page = (y >> 6) * (bw >> 1) + (x >> 7);
    return ((bp + page * 32 + bt32[(y >> 4) & 3][(x >> 4) & 7]) * 256 + ct8[y & 7][x & 15] + ((y & 8) << 4)) & 0x3FFFFFu;
}
static inline uint32_t addr4(uint32_t bp, uint32_t bw, uint32_t x, uint32_t y)
{
    uint32_t page = (y >> 7) * (bw >> 1) + (x >> 7);
    return ((bp + page * 32 + bt16[(y >> 4) & 7][(x >> 5) & 3]) * 512 + ct4[y & 7][x & 31] + ((y & 8) << 5)) & 0x7FFFFFu;
}

uint32_t scar_gs_addr(int psm, uint32_t bp, uint32_t bw, int x, int y)
{
    switch (psm) {
    case GS_CT32: case GS_CT24: case GS_T8H: case GS_T4HL: case GS_T4HH: return addr32(bp, bw, x, y, 0);
    case GS_Z32: case GS_Z24: return addr32(bp, bw, x, y, 24);
    case GS_CT16: return addr16(bp, bw, x, y, bt16, 0);
    case GS_CT16S: return addr16(bp, bw, x, y, bt16s, 0);
    case GS_Z16: return addr16(bp, bw, x, y, bt16, 24);
    case GS_Z16S: return addr16(bp, bw, x, y, bt16s, 24);
    case GS_T8: return addr8(bp, bw, x, y);
    case GS_T4: return addr4(bp, bw, x, y);
    }
    return 0;
}

int scar_gs_psm_bits(int psm)
{
    switch (psm) {
    case GS_CT32: case GS_Z32: return 32;
    case GS_CT24: case GS_Z24: return 24;
    case GS_CT16: case GS_CT16S: case GS_Z16: case GS_Z16S: return 16;
    case GS_T8: case GS_T8H: return 8;
    case GS_T4: case GS_T4HL: case GS_T4HH: return 4;
    }
    return 0;
}

uint32_t scar_gs_get(const ScarGs *gs, int psm, uint32_t bp, uint32_t bw, int x, int y)
{
    const uint32_t *m = gs->mem;
    uint32_t a = scar_gs_addr(psm, bp, bw, x, y);
    switch (psm) {
    case GS_CT32: case GS_Z32: return m[a];
    case GS_CT24: case GS_Z24: return m[a] & 0xFFFFFFu;
    case GS_CT16: case GS_CT16S: case GS_Z16: case GS_Z16S: return ((const uint16_t *)m)[a];
    case GS_T8: return ((const uint8_t *)m)[a];
    case GS_T4: return (((const uint8_t *)m)[a >> 1] >> ((a & 1) * 4)) & 15;
    case GS_T8H: return m[a] >> 24;
    case GS_T4HL: return (m[a] >> 24) & 15;
    case GS_T4HH: return m[a] >> 28;
    }
    return 0;
}

void scar_gs_put(ScarGs *gs, int psm, uint32_t bp, uint32_t bw, int x, int y, uint32_t v)
{
    uint32_t *m = gs->mem;
    uint32_t a = scar_gs_addr(psm, bp, bw, x, y);
    switch (psm) {
    case GS_CT32: case GS_Z32: m[a] = v; break;
    case GS_CT24: case GS_Z24: m[a] = (m[a] & 0xFF000000u) | (v & 0xFFFFFFu); break;
    case GS_CT16: case GS_CT16S: case GS_Z16: case GS_Z16S: ((uint16_t *)m)[a] = (uint16_t)v; break;
    case GS_T8: ((uint8_t *)m)[a] = (uint8_t)v; break;
    case GS_T4: {
        uint8_t *b = (uint8_t *)m + (a >> 1);
        int sh = (a & 1) * 4;
        *b = (uint8_t)((*b & (0xF0 >> sh)) | ((v & 15) << sh));
        break;
    }
    case GS_T8H: m[a] = (m[a] & 0x00FFFFFFu) | (v << 24); break;
    case GS_T4HL: m[a] = (m[a] & 0xF0FFFFFFu) | ((v & 15) << 24); break;
    case GS_T4HH: m[a] = (m[a] & 0x0FFFFFFFu) | ((v & 15) << 28); break;
    }
}

/* ================================================================ creation */
void scar_gs_reset(ScarGs *gs)
{
    memset(gs->reg, 0, sizeof gs->reg);
    gs->reg[GSR_PRMODECONT] = 1;
    gs->q = 1.0f;
    memset(gs->clut, 0, sizeof gs->clut);
    gs->cbp[0] = gs->cbp[1] = 0;
    gs->vqn = 0;
    memset(gs->vq, 0, sizeof gs->vq);
    memset(&gs->trx, 0, sizeof gs->trx);
    gs->trx.dir = 3;
    gs->st_dirty = 1;
}

ScarGs *scar_gs_create(void)
{
    ScarGs *gs = calloc(1, sizeof *gs);
    if (!gs) return NULL;
    gs->mem = calloc(1, SCAR_GS_MEM_BYTES);
    if (!gs->mem) { free(gs); return NULL; }
    gs->csr = &gs->own_csr;
    gs->be.draw = scar_gs_soft_draw;
    scar_gs_reset(gs);
    return gs;
}

void scar_gs_destroy(ScarGs *gs)
{
    if (!gs) return;
    free(gs->mem);
    free(gs);
}

static void will_read(ScarGs *gs, uint32_t bp, uint32_t bw, int psm, int x, int y, int w, int h)
{
    if (gs->be.mem_read) gs->be.mem_read(gs->be.user, gs, bp, bw, psm, x, y, w, h);
}
static void has_written(ScarGs *gs, uint32_t bp, uint32_t bw, int psm, int x, int y, int w, int h)
{
    if (gs->be.mem_write) gs->be.mem_write(gs->be.user, gs, bp, bw, psm, x, y, w, h);
}

/* ================================================================ CLUT */
static int indexed_bits(int psm)
{
    switch (psm) {
    case GS_T8: case GS_T8H: return 8;
    case GS_T4: case GS_T4HL: case GS_T4HH: return 4;
    }
    return 0;
}

static void clut_load(ScarGs *gs, uint64_t tex0)
{
    int bits = indexed_bits(BITS(tex0, 20, 6));
    uint32_t cbp = BITS(tex0, 37, 14), cpsm = BITS(tex0, 51, 4), csm = BITS(tex0, 55, 1), csa = BITS(tex0, 56, 5);
    int load = 0;
    switch (BITS(tex0, 61, 3)) {
    case 1: load = 1; break;
    case 2: load = 1; gs->cbp[0] = cbp; break;
    case 3: load = 1; gs->cbp[1] = cbp; break;
    case 4: load = gs->cbp[0] != cbp; gs->cbp[0] = cbp; break;
    case 5: load = gs->cbp[1] != cbp; gs->cbp[1] = cbp; break;
    }
    if (!load || !bits) return;
    int n = 1 << bits;
    if (cpsm != GS_CT32 && cpsm != GS_CT24 && cpsm != GS_CT16 && cpsm != GS_CT16S) {
        SCAR_LOUD(gs->stats.bad_clut, "GS: CLUT load with colour format %02x - not loaded\n", cpsm);
        return;
    }
    gs->stats.clut_loads++;
    if (gs->no_uploads) return;                       /* nothing was uploaded and nothing will be drawn */
    int wide = cpsm == GS_CT32 || cpsm == GS_CT24;
    uint32_t bw = 1, ox = 0, oy = 0;
    if (csm) {
        uint64_t tc = gs->reg[GSR_TEXCLUT];
        bw = BITS(tc, 0, 6); ox = BITS(tc, 6, 6) * 16; oy = BITS(tc, 12, 10);
        if (cpsm != GS_CT16) SCAR_LOUD(gs->stats.bad_clut, "GS: CSM2 CLUT load with colour format %02x (only CT16 is defined)\n", cpsm);
        will_read(gs, cbp, bw, cpsm, ox, oy, n, 1);
    } else will_read(gs, cbp, 1, cpsm, 0, 0, bits == 8 ? 16 : 8, bits == 8 ? 16 : 2);
    for (int i = 0; i < n; i++) {
        uint32_t x, y;
        if (csm) { x = ox + i; y = oy; }
        else if (bits == 8) {                         /* bits 3 and 4 of the index exchange places */
            uint32_t j = (i & 0xE7) | (i & 8) << 1 | (i & 16) >> 1;
            x = j & 15; y = j >> 4;
        } else { x = i & 7; y = i >> 3; }
        uint32_t c = scar_gs_get(gs, cpsm, cbp, bw, x, y);
        if (wide) {
            uint32_t k = ((csa & 15) * 16 + i) & 255;
            gs->clut[k] = (uint16_t)c;
            gs->clut[k + 256] = (uint16_t)(c >> 16);
        } else gs->clut[(csa * 16 + i) & 511] = (uint16_t)c;
    }
}

static inline uint32_t expand16(uint32_t c, const ScarGsState *st)
{
    uint32_t a = c & 0x8000 ? st->ta1 : (st->aem && !(c & 0x7FFF)) ? 0 : st->ta0;
    return (c & 31) << 3 | (c >> 5 & 31) << 11 | (c >> 10 & 31) << 19 | a << 24;
}
static inline uint32_t expand24(uint32_t c, const ScarGsState *st)
{
    c &= 0xFFFFFFu;
    return c | (uint32_t)((st->aem && !c) ? 0 : st->ta0) << 24;
}

uint32_t scar_gs_clut_entry(const ScarGs *gs, const ScarGsState *st, uint32_t i)
{
    if (st->cpsm == GS_CT32 || st->cpsm == GS_CT24) {
        uint32_t k = ((st->csa & 15u) * 16 + i) & 255;
        uint32_t c = gs->clut[k] | (uint32_t)gs->clut[k + 256] << 16;
        return st->cpsm == GS_CT32 ? c : expand24(c, st);
    }
    return expand16(gs->clut[(st->csa * 16u + i) & 511], st);
}

uint32_t scar_gs_texel(const ScarGs *gs, const ScarGsState *st, int l, int x, int y)
{
    uint32_t c = scar_gs_get(gs, st->tpsm, st->tbp[l], st->tbw[l], x, y);
    switch (st->tpsm) {
    case GS_CT32: case GS_Z32: return c;
    case GS_CT24: case GS_Z24: return expand24(c, st);
    case GS_CT16: case GS_CT16S: case GS_Z16: case GS_Z16S: return expand16(c, st);
    }
    return scar_gs_clut_entry(gs, st, c);
}

/* ================================================================ transfers */
static void trx_start(ScarGs *gs)
{
    uint64_t bb = gs->reg[GSR_BITBLTBUF], pos = gs->reg[GSR_TRXPOS], rr = gs->reg[GSR_TRXREG];
    int dir = BITS(gs->reg[GSR_TRXDIR], 0, 2);
    uint32_t w = BITS(rr, 0, 12), h = BITS(rr, 32, 12);
    uint32_t sbp = BITS(bb, 0, 14), sbw = BITS(bb, 16, 6), spsm = BITS(bb, 24, 6);
    uint32_t dbp = BITS(bb, 32, 14), dbw = BITS(bb, 48, 6), dpsm = BITS(bb, 56, 6);
    uint32_t sx = BITS(pos, 0, 11), sy = BITS(pos, 16, 11), dx = BITS(pos, 32, 11), dy = BITS(pos, 48, 11);
    memset(&gs->trx, 0, sizeof gs->trx);
    gs->trx.dir = 3;
    if (dir == 3 || !w || !h) return;
    if ((dir != 1 && !scar_gs_psm_bits(dpsm)) || (dir != 0 && !scar_gs_psm_bits(spsm))) {
        SCAR_LOUD(gs->stats.bad_psm, "GS: transfer with unknown pixel format (source %02x, destination %02x) dropped\n", spsm, dpsm);
        return;
    }
    if (dir == 2) {                                   /* local -> local, in the order TRXPOS.DIR asks for */
        int order = BITS(pos, 59, 2);
        gs->stats.moves++;
        if (scar_gs_psm_bits(spsm) != scar_gs_psm_bits(dpsm))
            SCAR_LOUD(gs->stats.move_bpp, "GS: local move between formats of different size (%02x -> %02x)\n", spsm, dpsm);
        will_read(gs, sbp, sbw, spsm, sx, sy, w, h);
        for (uint32_t j = 0; j < h; j++) {
            uint32_t yy = order & 1 ? h - 1 - j : j;
            for (uint32_t i = 0; i < w; i++) {
                uint32_t xx = order & 2 ? w - 1 - i : i;
                scar_gs_put(gs, dpsm, dbp, dbw, (dx + xx) & 2047, (dy + yy) & 2047,
                            scar_gs_get(gs, spsm, sbp, sbw, (sx + xx) & 2047, (sy + yy) & 2047));
            }
        }
        has_written(gs, dbp, dbw, dpsm, dx, dy, w, h);
        return;
    }
    gs->trx.dir = dir;
    gs->trx.w = w; gs->trx.h = h;
    if (dir == 0) {
        gs->stats.uploads++;
        gs->trx.bp = dbp; gs->trx.bw = dbw; gs->trx.psm = dpsm; gs->trx.x0 = dx; gs->trx.y0 = dy;
    } else {
        gs->stats.downloads++;
        gs->trx.bp = sbp; gs->trx.bw = sbw; gs->trx.psm = spsm; gs->trx.x0 = sx; gs->trx.y0 = sy;
        will_read(gs, sbp, sbw, spsm, sx, sy, w, h);
    }
}

static inline int trx_step(ScarGs *gs)                /* the next pixel; 1 = the rectangle is complete */
{
    if (++gs->trx.x < gs->trx.w) return 0;
    gs->trx.x = 0;
    if (++gs->trx.y < gs->trx.h) return 0;
    gs->trx.dir = 3;
    return 1;
}
static inline void trx_put(ScarGs *gs, uint32_t v)
{
    scar_gs_put(gs, gs->trx.psm, gs->trx.bp, gs->trx.bw, (gs->trx.x0 + gs->trx.x) & 2047, (gs->trx.y0 + gs->trx.y) & 2047, v);
}

void scar_gs_image(ScarGs *gs, const uint8_t *p, size_t n)
{
    if (gs->trx.dir != 0) {                           /* data beyond the rectangle is ignored by the GS too */
        gs->stats.hwreg_idle += n;
        return;
    }
    const uint8_t *e = p + n;
    uint32_t y0 = gs->trx.y, bp = gs->trx.bp, bw = gs->trx.bw, psm = gs->trx.psm;
    int nb = scar_gs_psm_bits(psm) / 8, over = 0;
    gs->stats.upload_bytes += n;
    if (gs->no_uploads) {                             /* same state afterwards, nothing written */
        int bits = scar_gs_psm_bits(psm);
        uint64_t have = (uint64_t)n * 8 + 8u * gs->trx.nacc, left = (uint64_t)(gs->trx.h - gs->trx.y) * gs->trx.w - gs->trx.x;
        uint64_t px = have / bits, at = (uint64_t)gs->trx.y * gs->trx.w + gs->trx.x + px;
        if (px >= left) { gs->trx.dir = 3; return; }
        gs->trx.nacc = (int)(have % bits / 8);
        gs->trx.x = at % gs->trx.w;
        gs->trx.y = at / gs->trx.w;
        return;
    }
    if (!nb) {
        while (p < e && !over) {
            uint8_t b = *p++;
            trx_put(gs, b & 15);
            if ((over = trx_step(gs))) break;
            trx_put(gs, b >> 4);
            over = trx_step(gs);
        }
    } else {
        uint32_t acc = gs->trx.acc;
        int k = gs->trx.nacc;
        while (p < e) {
            acc |= (uint32_t)*p++ << (8 * k);
            if (++k < nb) continue;
            trx_put(gs, acc);
            acc = 0; k = 0;
            if ((over = trx_step(gs))) break;
        }
        gs->trx.acc = acc; gs->trx.nacc = k;
    }
    uint32_t y1 = over ? gs->trx.h : gs->trx.y + 1;
    has_written(gs, bp, bw, psm, gs->trx.x0, gs->trx.y0 + y0, gs->trx.w, y1 - y0);
}

size_t scar_gs_read_fifo(ScarGs *gs, uint8_t *dst, size_t n)
{
    size_t o = 0;
    if (gs->trx.dir != 1) return 0;
    int bits = scar_gs_psm_bits(gs->trx.psm);
    while (o < n) {
        while (gs->trx.nrbits < 8 && gs->trx.y < gs->trx.h) {
            uint64_t v = scar_gs_get(gs, gs->trx.psm, gs->trx.bp, gs->trx.bw, (gs->trx.x0 + gs->trx.x) & 2047,
                                     (gs->trx.y0 + gs->trx.y) & 2047);
            gs->trx.rbits |= v << gs->trx.nrbits;
            gs->trx.nrbits += bits;
            if (++gs->trx.x == gs->trx.w) { gs->trx.x = 0; gs->trx.y++; }
        }
        if (gs->trx.nrbits <= 0) break;
        dst[o++] = (uint8_t)gs->trx.rbits;
        gs->trx.rbits >>= 8;
        gs->trx.nrbits = gs->trx.nrbits > 8 ? gs->trx.nrbits - 8 : 0;
    }
    if (gs->trx.y >= gs->trx.h && gs->trx.nrbits <= 0) gs->trx.dir = 3;
    return o;
}
size_t scar_gs_store_image(ScarGs *gs, uint64_t bitbltbuf, uint64_t trxpos, uint64_t trxreg, uint8_t *dst, size_t cap)
{
    uint32_t bp = BITS(bitbltbuf, 0, 14), bw = BITS(bitbltbuf, 16, 6), psm = BITS(bitbltbuf, 24, 6);
    uint32_t x0 = BITS(trxpos, 0, 11), y0 = BITS(trxpos, 16, 11), w = BITS(trxreg, 0, 12), h = BITS(trxreg, 32, 12);
    int bits = scar_gs_psm_bits(psm), nb = 0;
    size_t o = 0;
    uint64_t acc = 0;
    if (!bits) {
        SCAR_LOUD(gs->stats.bad_psm, "GS: image store from unknown pixel format %02x\n", psm);
        return 0;
    }
    gs->stats.downloads++;
    will_read(gs, bp, bw, psm, x0, y0, w, h);
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++) {
            acc |= (uint64_t)scar_gs_get(gs, psm, bp, bw, (x0 + x) & 2047, (y0 + y) & 2047) << nb;
            for (nb += bits; nb >= 8; nb -= 8, acc >>= 8) {
                if (o >= cap) return o;
                dst[o++] = (uint8_t)acc;
            }
        }
    if (nb && o < cap) dst[o++] = (uint8_t)acc;
    return o;
}

/* ================================================================ state */
static void mtba(ScarGs *gs, int c)                   /* TEX1.MTBA: MIPTBP1 from TEX0, levels one after another */
{
    uint64_t t = gs->reg[GSR_TEX0_1 + c];
    uint32_t bp = BITS(t, 0, 14), bw = BITS(t, 14, 6), w = 1u << BITS(t, 26, 4), h = 1u << BITS(t, 30, 4);
    int bits = scar_gs_psm_bits(BITS(t, 20, 6));
    uint64_t r = 0;
    if (h < w) h = w;
    for (int l = 0; l < 3; l++) {
        bp += (uint32_t)((((uint64_t)w * h * bits >> 3) + 255) >> 8);
        bw = bw > 1 ? bw >> 1 : 1;
        w = w > 1 ? w >> 1 : 1;
        h = h > 1 ? h >> 1 : 1;
        r |= (uint64_t)((bp & 0x3FFF) | bw << 14) << (20 * l);
    }
    gs->reg[GSR_MIPTBP1_1 + c] = r;
}

const ScarGsState *scar_gs_state(ScarGs *gs)
{
    ScarGsState *s = &gs->st;
    const uint64_t *r = gs->reg;
    if (!gs->st_dirty) return s;
    gs->st_dirty = 0;
    uint64_t m = r[GSR_PRMODECONT] & 1 ? r[GSR_PRIM] : r[GSR_PRMODE];
    s->prim = r[GSR_PRIM] & 7;
    s->iip = BITS(m, 3, 1); s->tme = BITS(m, 4, 1); s->fge = BITS(m, 5, 1); s->abe = BITS(m, 6, 1);
    s->aa1 = BITS(m, 7, 1); s->fst = BITS(m, 8, 1); s->ctxt = BITS(m, 9, 1); s->fix = BITS(m, 10, 1);
    int c = s->ctxt;
    uint64_t v = r[GSR_FRAME_1 + c];
    s->fbp = BITS(v, 0, 9) * 32; s->fbw = BITS(v, 16, 6); s->fpsm = BITS(v, 24, 6); s->fbmsk = (uint32_t)(v >> 32);
    v = r[GSR_ZBUF_1 + c];
    s->zbp = BITS(v, 0, 9) * 32; s->zpsm = BITS(v, 24, 4) | 0x30; s->zmsk = BITS(v, 32, 1);
    v = r[GSR_SCISSOR_1 + c];
    s->scx0 = BITS(v, 0, 11); s->scx1 = BITS(v, 16, 11); s->scy0 = BITS(v, 32, 11); s->scy1 = BITS(v, 48, 11);
    v = r[GSR_TEST_1 + c];
    s->ate = BITS(v, 0, 1); s->atst = BITS(v, 1, 3); s->aref = BITS(v, 4, 8); s->afail = BITS(v, 12, 2);
    s->date = BITS(v, 14, 1); s->datm = BITS(v, 15, 1); s->zte = BITS(v, 16, 1); s->ztst = BITS(v, 17, 2);
    v = r[GSR_ALPHA_1 + c];
    s->ba = BITS(v, 0, 2); s->bb = BITS(v, 2, 2); s->bc = BITS(v, 4, 2); s->bd = BITS(v, 6, 2); s->bfix = BITS(v, 32, 8);
    s->pabe = r[GSR_PABE] & 1; s->fba = r[GSR_FBA_1 + c] & 1; s->colclamp = r[GSR_COLCLAMP] & 1;
    s->dthe = r[GSR_DTHE] & 1; s->scanmsk = r[GSR_SCANMSK] & 3;
    for (int i = 0; i < 16; i++) {
        int d = (r[GSR_DIMX] >> (4 * i)) & 7;
        s->dimx[i >> 2][i & 3] = (int8_t)(d & 4 ? d - 8 : d);
    }
    v = r[GSR_FOGCOL];
    s->fogr = (uint8_t)v; s->fogg = (uint8_t)(v >> 8); s->fogb = (uint8_t)(v >> 16);
    v = r[GSR_TEX0_1 + c];
    s->tbp[0] = BITS(v, 0, 14); s->tbw[0] = BITS(v, 14, 6); s->tpsm = BITS(v, 20, 6); s->tw = BITS(v, 26, 4);
    s->th = BITS(v, 30, 4); s->tcc = BITS(v, 34, 1); s->tfx = BITS(v, 35, 2); s->cpsm = BITS(v, 51, 4);
    s->csm = BITS(v, 55, 1); s->csa = BITS(v, 56, 5);
    if (s->tw > 10) s->tw = 10;
    if (s->th > 10) s->th = 10;
    for (int l = 0; l < 6; l++) {
        uint64_t mt = r[(l < 3 ? GSR_MIPTBP1_1 : GSR_MIPTBP2_1) + c] >> (20 * (l % 3));
        s->tbp[l + 1] = BITS(mt, 0, 14);
        s->tbw[l + 1] = BITS(mt, 14, 6);
    }
    v = r[GSR_TEX1_1 + c];
    s->lcm = BITS(v, 0, 1); s->mxl = BITS(v, 2, 3); s->mmag = BITS(v, 5, 1); s->mmin = BITS(v, 6, 3);
    s->tl = BITS(v, 19, 2); s->k = BITS(v, 32, 12);
    if (s->k & 0x800) s->k -= 0x1000;
    if (s->mxl > 6) s->mxl = 6;
    v = r[GSR_CLAMP_1 + c];
    s->wms = BITS(v, 0, 2); s->wmt = BITS(v, 2, 2); s->minu = BITS(v, 4, 10); s->maxu = BITS(v, 14, 10);
    s->minv = BITS(v, 24, 10); s->maxv = BITS(v, 34, 10);
    v = r[GSR_TEXA];
    s->ta0 = (uint8_t)v; s->aem = BITS(v, 15, 1); s->ta1 = BITS(v, 32, 8);
    return s;
}

/* ================================================================ register writes */
static void emit(ScarGs *gs, int nv)
{
    const ScarGsState *st = scar_gs_state(gs);
    gs->stats.prims[st->prim]++;
    if (st->aa1) SCAR_LOUD(gs->stats.aa1, "GS: AA1 antialiasing asked for - edges are drawn without it\n");
    if (gs->be.draw) gs->be.draw(gs->be.user, gs, st, gs->vq, nv);
}

static void vertex(ScarGs *gs, uint32_t x, uint32_t y, uint32_t z, int draw)
{
    const uint64_t *r = gs->reg;
    uint64_t m = r[GSR_PRMODECONT] & 1 ? r[GSR_PRIM] : r[GSR_PRMODE];
    uint64_t of = r[GSR_XYOFFSET_1 + BITS(m, 9, 1)], c = r[GSR_RGBAQ], st = r[GSR_ST], uv = r[GSR_UV];
    int prim = r[GSR_PRIM] & 7;
    static const uint8_t need[8] = {1, 2, 2, 3, 3, 3, 2, 0};
    if (prim == 7) {
        SCAR_LOUD(gs->stats.bad_prim, "GS: vertex with primitive type 7 (prohibited) ignored\n");
        return;
    }
    ScarGsVertex *v = &gs->vq[gs->vqn];
    uint32_t w;
    v->x = (int32_t)x - (int32_t)BITS(of, 0, 16);
    v->y = (int32_t)y - (int32_t)BITS(of, 32, 16);
    v->z = z;
    v->r = (uint8_t)c; v->g = (uint8_t)(c >> 8); v->b = (uint8_t)(c >> 16); v->a = (uint8_t)(c >> 24);
    w = (uint32_t)(c >> 32); memcpy(&v->q, &w, 4);
    w = (uint32_t)st; memcpy(&v->s, &w, 4);
    w = (uint32_t)(st >> 32); memcpy(&v->t, &w, 4);
    v->u = BITS(uv, 0, 14); v->v = BITS(uv, 16, 14);
    v->f = (uint8_t)(r[GSR_FOG] >> 56);
    if (++gs->vqn < need[prim]) return;
    if (draw) emit(gs, need[prim]);
    switch (prim) {
    case 2: gs->vq[0] = gs->vq[1]; gs->vqn = 1; break;
    case 4: gs->vq[0] = gs->vq[1]; gs->vq[1] = gs->vq[2]; gs->vqn = 2; break;
    case 5: gs->vq[1] = gs->vq[2]; gs->vqn = 2; break;
    default: gs->vqn = 0;
    }
}

static void tex0_written(ScarGs *gs, int c)
{
    clut_load(gs, gs->reg[GSR_TEX0_1 + c]);
    if (BITS(gs->reg[GSR_TEX1_1 + c], 9, 1)) mtba(gs, c);
}

static void event(ScarGs *gs, int what)
{
    *gs->csr |= (uint32_t)what;
    if (gs->event) gs->event(gs->event_user, what);
}

void scar_gs_write(ScarGs *gs, uint32_t reg, uint64_t v)
{
    switch (reg) {
    case GSR_PRIM:
        gs->reg[reg] = v & 0x7FF;
        gs->vqn = 0;
        gs->st_dirty = 1;
        return;
    case GSR_RGBAQ: case GSR_ST: case GSR_UV: case GSR_FOG:
        gs->reg[reg] = v;
        return;
    case GSR_XYZF2: case GSR_XYZF3:
        gs->reg[GSR_FOG] = v & 0xFF00000000000000ull;
        vertex(gs, BITS(v, 0, 16), BITS(v, 16, 16), BITS(v, 32, 24), reg == GSR_XYZF2);
        return;
    case GSR_XYZ2: case GSR_XYZ3:
        vertex(gs, BITS(v, 0, 16), BITS(v, 16, 16), (uint32_t)(v >> 32), reg == GSR_XYZ2);
        return;
    case GSR_TEX0_1: case GSR_TEX0_1 + 1:
        gs->reg[reg] = v;
        gs->st_dirty = 1;
        tex0_written(gs, reg - GSR_TEX0_1);
        return;
    case GSR_TEX2_1: case GSR_TEX2_1 + 1: {           /* PSM and the CLUT fields of TEX0 alone */
        const uint64_t mask = 0x3Full << 20 | 0xFFFFFFE000000000ull;
        uint64_t *t = &gs->reg[GSR_TEX0_1 + reg - GSR_TEX2_1];
        gs->reg[reg] = v;
        *t = (*t & ~mask) | (v & mask);
        gs->st_dirty = 1;
        clut_load(gs, *t);
        return;
    }
    case GSR_TEX1_1: case GSR_TEX1_1 + 1:
        gs->reg[reg] = v;
        gs->st_dirty = 1;
        return;
    case GSR_CLAMP_1: case GSR_CLAMP_1 + 1: case GSR_XYOFFSET_1: case GSR_XYOFFSET_1 + 1: case GSR_PRMODECONT:
    case GSR_PRMODE: case GSR_TEXCLUT: case GSR_SCANMSK: case GSR_MIPTBP1_1: case GSR_MIPTBP1_1 + 1: case GSR_MIPTBP2_1:
    case GSR_MIPTBP2_1 + 1: case GSR_TEXA: case GSR_FOGCOL: case GSR_SCISSOR_1: case GSR_SCISSOR_1 + 1:
    case GSR_ALPHA_1: case GSR_ALPHA_1 + 1: case GSR_DIMX: case GSR_DTHE: case GSR_COLCLAMP: case GSR_TEST_1:
    case GSR_TEST_1 + 1: case GSR_PABE: case GSR_FBA_1: case GSR_FBA_1 + 1: case GSR_FRAME_1: case GSR_FRAME_1 + 1:
    case GSR_ZBUF_1: case GSR_ZBUF_1 + 1:
        gs->reg[reg] = v;
        gs->st_dirty = 1;
        return;
    case GSR_TEXFLUSH: return;                        /* no texture cache here */
    case GSR_BITBLTBUF: case GSR_TRXPOS: case GSR_TRXREG:
        gs->reg[reg] = v;
        return;
    case GSR_TRXDIR:
        gs->reg[reg] = v;
        trx_start(gs);
        return;
    case GSR_HWREG: {
        uint8_t b[8];
        memcpy(b, &v, 8);
        scar_gs_image(gs, b, 8);
        return;
    }
    case GSR_SIGNAL: {
        uint32_t id = (uint32_t)v, mask = (uint32_t)(v >> 32), old = (uint32_t)gs->siglblid;
        gs->stats.signals++;
        if (*gs->csr & SCAR_GS_EV_SIGNAL)             /* the console's GS would wait here for the CPU */
            SCAR_LOUD(gs->stats.signal_overrun, "GS: SIGNAL written while the previous one is not acknowledged\n");
        gs->siglblid = (gs->siglblid & 0xFFFFFFFF00000000ull) | ((old & ~mask) | (id & mask));
        event(gs, SCAR_GS_EV_SIGNAL);
        return;
    }
    case GSR_FINISH:
        gs->stats.finishes++;
        event(gs, SCAR_GS_EV_FINISH);
        return;
    case GSR_LABEL: {
        uint32_t id = (uint32_t)v, mask = (uint32_t)(v >> 32), old = (uint32_t)(gs->siglblid >> 32);
        gs->stats.labels++;
        gs->siglblid = (gs->siglblid & 0xFFFFFFFFull) | (uint64_t)((old & ~mask) | (id & mask)) << 32;
        return;
    }
    case 0x0F: return;                                /* GIF NOP */
    }
    SCAR_LOUD(gs->stats.bad_reg, "GS: write to unknown register %02x (%016llx) ignored\n", reg, (unsigned long long)v);
}

/* ================================================================ software drawing */
static inline int wrap(int c, int mode, int size, int lo, int hi)
{
    switch (mode) {
    case 0: return c & (size - 1);
    case 1: return c < 0 ? 0 : c >= size ? size - 1 : c;
    case 2: return c < lo ? lo : c > hi ? hi : c;
    }
    return (c & lo) | hi;
}

static uint32_t sample(const ScarGs *gs, const ScarGsState *s, int l, int u, int v, int linear)
{
    int w = (1 << s->tw) >> l, h = (1 << s->th) >> l;
    int u0 = s->minu >> l, u1 = s->maxu >> l, v0 = s->minv >> l, v1 = s->maxv >> l;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (!linear)
        return scar_gs_texel(gs, s, l, wrap(u >> 4, s->wms, w, u0, u1), wrap(v >> 4, s->wmt, h, v0, v1));
    u -= 8; v -= 8;
    int fu = u & 15, fv = v & 15;
    int xa = wrap(u >> 4, s->wms, w, u0, u1), xb = wrap((u >> 4) + 1, s->wms, w, u0, u1);
    int ya = wrap(v >> 4, s->wmt, h, v0, v1), yb = wrap((v >> 4) + 1, s->wmt, h, v0, v1);
    uint32_t a = scar_gs_texel(gs, s, l, xa, ya), b = scar_gs_texel(gs, s, l, xb, ya);
    uint32_t c = scar_gs_texel(gs, s, l, xa, yb), d = scar_gs_texel(gs, s, l, xb, yb), r = 0;
    for (int i = 0; i < 32; i += 8) {
        uint32_t p = (a >> i & 255) * (16 - fu) + (b >> i & 255) * fu, q = (c >> i & 255) * (16 - fu) + (d >> i & 255) * fu;
        r |= ((p * (16 - fv) + q * fv) >> 8) << i;
    }
    return r;
}

/* u, v: 1/16 texels of level 0; q: for the level of detail (0 = none: K alone) */
static uint32_t texture(const ScarGs *gs, const ScarGsState *s, int u, int v, float q)
{
    double lod = s->k / 16.0;
    if (!s->lcm && !s->fst) {
        double a = fabs((double)q);
        lod += a > 0 ? -log2(a) * (1 << s->tl) : 1e6;
    }
    if (lod <= 0) return sample(gs, s, 0, u, v, s->mmag);
    if (s->mmin < 2 || !s->mxl) return sample(gs, s, 0, u, v, s->mmin >= 2 ? s->mmin >= 4 : s->mmin & 1);
    int linear = s->mmin >= 4;
    if (lod > s->mxl) lod = s->mxl;
    if (!(s->mmin & 1)) {                             /* the nearest level */
        int l = (int)(lod + 0.5);
        if (l > s->mxl) l = s->mxl;
        return sample(gs, s, l, u >> l, v >> l, linear);
    }
    int l = (int)lod, f = (int)((lod - l) * 16);
    uint32_t a = sample(gs, s, l, u >> l, v >> l, linear);
    if (!f || l >= s->mxl) return a;
    uint32_t b = sample(gs, s, l + 1, u >> (l + 1), v >> (l + 1), linear), r = 0;
    for (int i = 0; i < 32; i += 8) r |= (((a >> i & 255) * (16 - f) + (b >> i & 255) * f) >> 4) << i;
    return r;
}

static inline int sat8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

/* 1/16 texel units; the small bias keeps exact products from falling one unit short in floating point */
static inline int texcoord(double s, double q, int log2size)
{
    double v = q != 0 ? s / q * (double)(16 << log2size) : s >= 0 ? 1e9 : -1e9;
    if (!(v > -1e9)) return -1000000000;
    if (v > 1e9) return 1000000000;
    return (int)floor(v + 1.0 / 256);
}

typedef struct { int r, g, b, a, f, u, v; float q; } Frag;

static void pixel(ScarGs *gs, const ScarGsState *s, int x, int y, uint32_t z, const Frag *fr)
{
    int r = fr->r, g = fr->g, b = fr->b, a = fr->a;
    if (s->scanmsk >= 2 && (y & 1) == (s->scanmsk & 1)) return;
    if (s->tme) {
        uint32_t t = texture(gs, s, fr->u, fr->v, fr->q);
        int tr = t & 255, tg = t >> 8 & 255, tb = t >> 16 & 255, ta = t >> 24, af = a;
        switch (s->tfx) {
        case 0:                                       /* MODULATE */
            r = sat8(tr * r >> 7); g = sat8(tg * g >> 7); b = sat8(tb * b >> 7);
            if (s->tcc) a = sat8(ta * af >> 7);
            break;
        case 1:                                       /* DECAL */
            r = tr; g = tg; b = tb;
            if (s->tcc) a = ta;
            break;
        default:                                      /* HIGHLIGHT, HIGHLIGHT2 */
            r = sat8((tr * r >> 7) + af); g = sat8((tg * g >> 7) + af); b = sat8((tb * b >> 7) + af);
            if (s->tcc) a = s->tfx == 2 ? sat8(ta + af) : ta;
        }
    }
    if (s->fge) {
        r = s->fogr + ((r - s->fogr) * fr->f >> 8);
        g = s->fogg + ((g - s->fogg) * fr->f >> 8);
        b = s->fogb + ((b - s->fogb) * fr->f >> 8);
    }
    /* tests */
    int wf = 1, wz = !s->zmsk && s->zte, wa = 1;
    if (s->ate) {
        int ok = 0;
        switch (s->atst) {
        case 1: ok = 1; break;
        case 2: ok = a < s->aref; break;
        case 3: ok = a <= s->aref; break;
        case 4: ok = a == s->aref; break;
        case 5: ok = a >= s->aref; break;
        case 6: ok = a > s->aref; break;
        case 7: ok = a != s->aref; break;
        }
        if (!ok) switch (s->afail) {
        case 0: return;
        case 1: wz = 0; break;                        /* FB_ONLY */
        case 2: wf = 0; break;                        /* ZB_ONLY */
        case 3: wz = 0; wa = s->fpsm != GS_CT32; break;   /* RGB_ONLY (in other formats: FB_ONLY) */
        }
    }
    uint32_t d = scar_gs_get(gs, s->fpsm, s->fbp, s->fbw, x, y);
    int fbits = scar_gs_psm_bits(s->fpsm), dr, dg, db, da;
    if (fbits == 16) {
        dr = (d & 31) << 3; dg = (d >> 5 & 31) << 3; db = (d >> 10 & 31) << 3; da = d >> 15 << 7;
    } else {
        dr = d & 255; dg = d >> 8 & 255; db = d >> 16 & 255; da = fbits == 24 ? 0x80 : (int)(d >> 24);
    }
    if (s->date && fbits != 24 && (da >> 7) != s->datm) return;
    if (s->zte) {
        uint32_t zmax = s->zpsm == GS_Z32 ? 0xFFFFFFFFu : s->zpsm == GS_Z24 ? 0xFFFFFFu : 0xFFFFu;
        if (z > zmax) z = zmax;
        if (s->ztst == 0) return;
        if (s->ztst >= 2) {
            uint32_t dz = scar_gs_get(gs, s->zpsm, s->zbp, s->fbw, x, y);
            if (s->ztst == 2 ? z < dz : z <= dz) return;
        }
        if (wz) scar_gs_put(gs, s->zpsm, s->zbp, s->fbw, x, y, z);
    }
    if (!wf) return;
    /* blending */
    if (s->abe && !(s->pabe && !(a & 0x80))) {
        int A[4][3] = {{r, g, b}, {dr, dg, db}, {0, 0, 0}, {0, 0, 0}};
        int c = s->bc == 0 ? a : s->bc == 1 ? da : s->bfix;
        r = ((A[s->ba][0] - A[s->bb][0]) * c >> 7) + A[s->bd][0];
        g = ((A[s->ba][1] - A[s->bb][1]) * c >> 7) + A[s->bd][1];
        b = ((A[s->ba][2] - A[s->bb][2]) * c >> 7) + A[s->bd][2];
    }
    if (s->dthe && fbits == 16) {
        int k = s->dimx[y & 3][x & 3];
        r += k; g += k; b += k;
    }
    if (s->colclamp) { r = sat8(r); g = sat8(g); b = sat8(b); }
    else { r &= 255; g &= 255; b &= 255; }
    if (s->fba) a |= 0x80;
    uint32_t m = s->fbmsk, n;
    if (!wa) m |= 0xFF000000u;
    if (fbits == 16) {
        n = (uint32_t)(r >> 3 | (g >> 3) << 5 | (b >> 3) << 10 | (a >> 7) << 15);
        m = (m >> 3 & 31) | (m >> 11 & 31) << 5 | (m >> 19 & 31) << 10 | (m >> 31) << 15;
    } else n = (uint32_t)r | (uint32_t)g << 8 | (uint32_t)b << 16 | (uint32_t)a << 24;
    scar_gs_put(gs, s->fpsm, s->fbp, s->fbw, x, y, (n & ~m) | (d & m));
    gs->stats.pixels++;
}

static inline int ceil16(int v) { return (v + 15) >> 4; }
static inline int64_t fdiv(int64_t a, int64_t b)      /* floor, b > 0 */
{
    int64_t q = a / b;
    return q - (a % b < 0);
}

static void draw_point(ScarGs *gs, const ScarGsState *s, const ScarGsVertex *v)
{
    int x = (v->x + 8) >> 4, y = (v->y + 8) >> 4;
    if (x < s->scx0 || x > s->scx1 || y < s->scy0 || y > s->scy1) return;
    Frag f = {v->r, v->g, v->b, v->a, v->f, v->u, v->v, v->q};
    if (!s->fst) { f.u = texcoord(v->s, v->q, s->tw); f.v = texcoord(v->t, v->q, s->th); }
    pixel(gs, s, x, y, v->z, &f);
}

static void draw_line(ScarGs *gs, const ScarGsState *s, const ScarGsVertex *a, const ScarGsVertex *b)
{
    const ScarGsVertex *last = b;
    int dx = b->x - a->x, dy = b->y - a->y, xm = abs(dx) >= abs(dy);
    if (xm ? dx < 0 : dy < 0) { const ScarGsVertex *t = a; a = b; b = t; }
    int m0 = xm ? a->x : a->y, m1 = xm ? b->x : b->y, n0 = xm ? a->y : a->x, n1 = xm ? b->y : b->x;
    int64_t len = m1 - m0;
    for (int p = ceil16(m0); p < ceil16(m1); p++) {
        int64_t t = (int64_t)p * 16 - m0;
        int o = (int)((n0 + fdiv((int64_t)(n1 - n0) * t, len) + 8) >> 4), x = xm ? p : o, y = xm ? o : p;
        if (x < s->scx0 || x > s->scx1 || y < s->scy0 || y > s->scy1) continue;
        double k = (double)t / (double)len;
        Frag f = {last->r, last->g, last->b, last->a, 0, 0, 0, 0};
#define L(A) (int)(a->A + fdiv((int64_t)(b->A - a->A) * t, len))
#define D(A) ((double)a->A + ((double)b->A - (double)a->A) * k)
        if (s->iip) { f.r = L(r); f.g = L(g); f.b = L(b); f.a = L(a); }
        f.f = L(f);
        if (s->tme) {
            if (s->fst) { f.u = L(u); f.v = L(v); f.q = 1; }
            else { double q = D(q); f.u = texcoord(D(s), q, s->tw); f.v = texcoord(D(t), q, s->th); f.q = (float)q; }
        }
        pixel(gs, s, x, y, (uint32_t)floor(D(z) + 1.0 / 4096), &f);
#undef L
#undef D
    }
}

static void draw_triangle(ScarGs *gs, const ScarGsState *s, const ScarGsVertex *v)
{
    const ScarGsVertex *a = &v[0], *b = &v[1], *c = &v[2];
    int64_t area = (int64_t)(b->x - a->x) * (c->y - a->y) - (int64_t)(b->y - a->y) * (c->x - a->x);
    if (!area) return;
    if (area < 0) { const ScarGsVertex *t = b; b = c; c = t; area = -area; }
#define MIN3(p, q, r) ((p) < (q) ? ((p) < (r) ? (p) : (r)) : ((q) < (r) ? (q) : (r)))
#define MAX3(p, q, r) ((p) > (q) ? ((p) > (r) ? (p) : (r)) : ((q) > (r) ? (q) : (r)))
    int x0 = ceil16(MIN3(a->x, b->x, c->x)), x1 = MAX3(a->x, b->x, c->x) >> 4;
    int y0 = ceil16(MIN3(a->y, b->y, c->y)), y1 = MAX3(a->y, b->y, c->y) >> 4;
    if (x0 < s->scx0) x0 = s->scx0;
    if (y0 < s->scy0) y0 = s->scy0;
    if (x1 > s->scx1) x1 = s->scx1;
    if (y1 > s->scy1) y1 = s->scy1;
    if (x0 > x1 || y0 > y1) return;
    const ScarGsVertex *e[3][2] = {{b, c}, {c, a}, {a, b}};
    int64_t row[3], stx[3], sty[3], bias[3];
    for (int i = 0; i < 3; i++) {
        int ex = e[i][1]->x - e[i][0]->x, ey = e[i][1]->y - e[i][0]->y;
        row[i] = (int64_t)ex * (y0 * 16 - e[i][0]->y) - (int64_t)ey * (x0 * 16 - e[i][0]->x);
        stx[i] = -(int64_t)ey * 16;
        sty[i] = (int64_t)ex * 16;
        bias[i] = ey < 0 || (ey == 0 && ex > 0) ? 0 : 1;    /* left and top edges own the pixels exactly on them */
    }
    Frag f = {v[2].r, v[2].g, v[2].b, v[2].a, 0, 0, 0, 1};
    double inv = 1.0 / (double)area;
    for (int y = y0; y <= y1; y++) {
        int64_t w0 = row[0], w1 = row[1], w2 = row[2];
        for (int x = x0; x <= x1; x++, w0 += stx[0], w1 += stx[1], w2 += stx[2]) {
            if (w0 < bias[0] || w1 < bias[1] || w2 < bias[2]) continue;
            double k1 = (double)w1 * inv, k2 = (double)w2 * inv;
#define L(A) (int)(a->A + fdiv(w1 * (b->A - a->A) + w2 * (c->A - a->A), area))
#define D(A) ((double)a->A + ((double)b->A - (double)a->A) * k1 + ((double)c->A - (double)a->A) * k2)
            if (s->iip) { f.r = L(r); f.g = L(g); f.b = L(b); f.a = L(a); }
            if (s->fge) f.f = L(f);
            if (s->tme) {
                if (s->fst) { f.u = L(u); f.v = L(v); }
                else { double q = D(q); f.u = texcoord(D(s), q, s->tw); f.v = texcoord(D(t), q, s->th); f.q = (float)q; }
            }
            double z = floor(D(z) + 1.0 / 4096);
            pixel(gs, s, x, y, z <= 0 ? 0 : z >= 4294967295.0 ? 0xFFFFFFFFu : (uint32_t)z, &f);
#undef L
#undef D
        }
        for (int i = 0; i < 3; i++) row[i] += sty[i];
    }
}

static void draw_sprite(ScarGs *gs, const ScarGsState *s, const ScarGsVertex *a, const ScarGsVertex *b)
{
    int dx = b->x - a->x, dy = b->y - a->y;
    if (!dx || !dy) return;
    int x0 = ceil16(dx > 0 ? a->x : b->x), x1 = ceil16(dx > 0 ? b->x : a->x) - 1;
    int y0 = ceil16(dy > 0 ? a->y : b->y), y1 = ceil16(dy > 0 ? b->y : a->y) - 1;
    if (x0 < s->scx0) x0 = s->scx0;
    if (y0 < s->scy0) y0 = s->scy0;
    if (x1 > s->scx1) x1 = s->scx1;
    if (y1 > s->scy1) y1 = s->scy1;
    Frag f = {b->r, b->g, b->b, b->a, b->f, 0, 0, b->q};
    for (int y = y0; y <= y1; y++) {
        int64_t ty = (int64_t)y * 16 - a->y;
        if (s->fst) f.v = a->v + (int)fdiv((int64_t)(b->v - a->v) * ty * (dy < 0 ? -1 : 1), abs(dy));
        else f.v = texcoord(a->t + ((double)b->t - a->t) * (double)ty / dy, b->q, s->th);
        for (int x = x0; x <= x1; x++) {
            int64_t tx = (int64_t)x * 16 - a->x;
            if (s->fst) f.u = a->u + (int)fdiv((int64_t)(b->u - a->u) * tx * (dx < 0 ? -1 : 1), abs(dx));
            else f.u = texcoord(a->s + ((double)b->s - a->s) * (double)tx / dx, b->q, s->tw);
            pixel(gs, s, x, y, b->z, &f);
        }
    }
}

#ifdef SCAR_TEST_SCRIPT
int scar_vu_hit;
/* own PC only: SCAR_PIXEL=x,y: every primitive that changes that point of the picture (640 wide, at 46h) or of the shadows' buffer (167h) is told */
#include <stdlib.h>
static void soft_draw(void *user, ScarGs *gs, const ScarGsState *s, const ScarGsVertex *v, int nv);
void scar_gs_soft_draw(void *user, ScarGs *gs, const ScarGsState *s, const ScarGsVertex *v, int nv)
{
    static int x = -2, y, told;
    static unsigned n;
    if (x == -2) { const char *e = getenv("SCAR_PIXEL"); x = -1; if (e) sscanf(e, "%d,%d", &x, &y); }
    {   /* SCAR_FB=fbp:psm (hex): every primitive drawn into that buffer (SCAR_TEX=tbp: only those with that texture) */
        static int fb = -2, psm, left = 60000;
        if (fb == -2) { const char *e = getenv("SCAR_FB"); fb = -1; if (e) sscanf(e, "%x:%x", &fb, &psm); }
        static int tb = -2; if (tb == -2) { const char *e = getenv("SCAR_TEX"); tb = e ? (int)strtol(e, 0, 16) : -1; }
        if (fb >= 0 && s->fbp / 32 == fb && s->fpsm == psm && (tb < 0 || (s->tme && (int)s->tbp[0] == tb)) && (scar_vu_hit = 1, left-- > 0)) {
            scar_gfx_logf("INTO prim %d abe %d %d%d%d%d fix %02x tme %d %x mask %08x test %d %d %02x %d date %d %d z %d %d:", s->prim, s->abe, s->ba, s->bb, s->bc, s->bd, s->bfix, s->tme, s->tbp[0], s->fbmsk, s->ate, s->atst, s->aref, s->afail, s->date, s->datm, s->ztst, s->zmsk);
            for (int k = 0; k < nv; k++) scar_gfx_logf(" (%d,%d z %u %02x%02x%02x%02x)", v[k].x / 16, v[k].y / 16, v[k].z, v[k].r, v[k].g, v[k].b, v[k].a);
            scar_gfx_logf("\n");
        }
    }
    {   /* SCAR_PRIMS=tbp: every primitive with that texture (hex) or with none (0) after another one of it; ffff: every sprite */
        static int want = -2, left = 60000;
        if (want == -2) { const char *e = getenv("SCAR_PRIMS"); want = e ? (int)strtol(e, 0, 16) : -1; }
        if (want >= 0 && (want == 0xFFFF ? s->prim == 6 : s->tme && (int)s->tbp[0] == want) && (scar_vu_hit = 1, left-- > 0))
            for (int k = 0; k < nv; k++) scar_gfx_logf("PRIM %d fb %x tex %x/%d/%d abe %d %d%d%d%d fix %02x tcc %d tfx %d mask %08x fst %d: %d,%d z %u %02x%02x%02x%02x st %.4f %.4f uv %d %d\n", s->prim, s->fbp / 32, s->tme ? s->tbp[0] : 0, s->tpsm, s->fpsm, s->abe, s->ba, s->bb, s->bc, s->bd, s->bfix, s->tcc, s->tfx, s->fbmsk, s->fst, v[k].x / 16, v[k].y / 16, v[k].z, v[k].r, v[k].g, v[k].b, v[k].a, v[k].s / v[k].q, v[k].t / v[k].q, v[k].u / 16, v[k].v / 16);
    }
    {   /* SCAR_ALPHA=1: the picture (640 x 448, 4 bytes a point) as it is when the shadows of people are laid over it: alpha-N.raw */
        static int want = -2, k;
        if (want == -2) want = getenv("SCAR_ALPHA") != NULL;
        if (want && s->prim == 6 && s->fbp / 32 == 0x46 && s->tme && s->tbp[0] == 0x2ce0 && s->tpsm == 10 && v[0].x / 16 == 0 && v[0].y / 16 == 0) {
            char nm[32];
            snprintf(nm, sizeof nm, "alpha-%d.raw", k++);
            FILE *o = fopen(nm, "wb");
            for (int j = 0; j < 448; j++) for (int i = 0; i < 640; i++) { const uint32_t c = scar_gs_get(gs, GS_CT32, 0x46 * 32, 10, i, j); fwrite(&c, 4, 1, o); }
            fclose(o);
        }
    }
    if (x < 0 || told > 6000) { soft_draw(user, gs, s, v, nv); return; }
    n++;
    const uint32_t a = scar_gs_get(gs, GS_CT32, 0x46 * 32, 10, x, y), b = scar_gs_get(gs, GS_CT32, 0x167 * 32, 10, x, y);
    soft_draw(user, gs, s, v, nv);
    const uint32_t c = scar_gs_get(gs, GS_CT32, 0x46 * 32, 10, x, y), d = scar_gs_get(gs, GS_CT32, 0x167 * 32, 10, x, y);
    if (a != c || b != d) {
        told++;
        scar_gfx_logf("PIXEL %u: picture %08x -> %08x, shadows %08x -> %08x: prim %d fb %x psm %x mask %08x alpha %d%d%d%d fix %02x on %d test a %d %d %02x date %d %d z %d tex %d %x psm %x fst %d colour %02x%02x%02x%02x at %d,%d %d,%d uv %d,%d %d,%d st %.3f,%.3f/%.3f %.3f,%.3f/%.3f\n", n, a, c, b, d, s->prim, s->fbp / 32,
                      s->fpsm, s->fbmsk, s->ba, s->bb, s->bc, s->bd, s->bfix, s->abe, s->ate, s->atst, s->aref, s->date, s->datm, s->ztst, s->tme, s->tbp[0], s->tpsm, s->fst, v[nv - 1].r, v[nv - 1].g, v[nv - 1].b, v[nv - 1].a, v[0].x / 16, v[0].y / 16, v[nv - 1].x / 16, v[nv - 1].y / 16, v[0].u / 16, v[0].v / 16, v[nv - 1].u / 16, v[nv - 1].v / 16, v[0].s, v[0].t, v[0].q, v[nv - 1].s, v[nv - 1].t, v[nv - 1].q);
    }
}
static void soft_draw(void *user, ScarGs *gs, const ScarGsState *s, const ScarGsVertex *v, int nv)
#else
void scar_gs_soft_draw(void *user, ScarGs *gs, const ScarGsState *s, const ScarGsVertex *v, int nv)
#endif
{
    (void)user; (void)nv;
    int fb = scar_gs_psm_bits(s->fpsm);
    if (fb < 16) {
        SCAR_LOUD(gs->stats.bad_psm, "GS: drawing into frame format %02x is not possible - primitive dropped\n", s->fpsm);
        return;
    }
    if (scar_gs_psm_bits(s->zpsm) < 16 && s->zte) {
        SCAR_LOUD(gs->stats.bad_psm, "GS: depth buffer with unknown format %02x - primitive dropped\n", s->zpsm);
        return;
    }
    if (s->tme && !scar_gs_psm_bits(s->tpsm)) {
        SCAR_LOUD(gs->stats.bad_psm, "GS: texture with unknown format %02x - primitive dropped\n", s->tpsm);
        return;
    }
    if (!s->zte) SCAR_LOUD(gs->stats.bad_zte, "GS: TEST.ZTE = 0 (prohibited) - drawn with no depth test or write\n");
    switch (s->prim) {
    case 0: draw_point(gs, s, v); break;
    case 1: case 2: draw_line(gs, s, &v[0], &v[1]); break;
    case 3: case 4: case 5: draw_triangle(gs, s, v); break;
    case 6: draw_sprite(gs, s, &v[0], &v[1]); break;
    }
}

/* ================================================================ read-out */
typedef struct { int on, x, y, w, h, magh, magv; uint32_t bp, bw, psm, dbx, dby; } Circuit;

static Circuit circuit(int on, uint64_t fb, uint64_t d)
{
    Circuit c;
    c.on = on;
    c.bp = BITS(fb, 0, 9) * 32; c.bw = BITS(fb, 9, 6); c.psm = BITS(fb, 15, 5); c.dbx = BITS(fb, 32, 11); c.dby = BITS(fb, 43, 11);
    c.magh = BITS(d, 23, 4) + 1; c.magv = BITS(d, 27, 2) + 1;
    c.x = BITS(d, 0, 12); c.y = BITS(d, 12, 11);
    c.w = (int)(BITS(d, 32, 12) + 1) / c.magh; c.h = (int)(BITS(d, 44, 11) + 1) / c.magv;
    return c;
}

int scar_gs_display(ScarGs *gs, const ScarGsDisplay *d, uint8_t *rgb, size_t cap, int *pw, int *ph)
{
    Circuit c[2] = {circuit(d->pmode & 1, d->dispfb1, d->display1), circuit(d->pmode >> 1 & 1, d->dispfb2, d->display2)};
    int frame_mode = (d->smode2 & 3) == 3;            /* interlaced, each field shows every line: the buffer has half */
    int x0 = 1 << 30, y0 = 1 << 30, x1 = 0, y1 = 0, mh = 1, mv = 1;
    for (int i = 1; i >= 0; i--) {
        if (!c[i].on) continue;
        int b = scar_gs_psm_bits(c[i].psm);
        if (b < 16 || c[i].psm >= 0x30) {
            SCAR_LOUD(gs->stats.bad_psm, "GS: display circuit %d reads format %02x - not shown\n", i + 1, c[i].psm);
            c[i].on = 0;
            continue;
        }
        if (x0 == 1 << 30) { mh = c[i].magh; mv = c[i].magv; }
        if (c[i].x < x0) x0 = c[i].x;
        if (c[i].y < y0) y0 = c[i].y;
        if (c[i].x + c[i].w * c[i].magh > x1) x1 = c[i].x + c[i].w * c[i].magh;
        if (c[i].y + c[i].h * c[i].magv > y1) y1 = c[i].y + c[i].h * c[i].magv;
    }
    if (!c[0].on && !c[1].on) return 0;
    int w = (x1 - x0 + mh - 1) / mh, h = (y1 - y0 + mv - 1) / mv;
    if (w <= 0 || h <= 0 || (size_t)w * h * 3 > cap) return 0;
    for (int i = 0; i < 2; i++)
        if (c[i].on) will_read(gs, c[i].bp, c[i].bw, c[i].psm, c[i].dbx, c[i].dby, c[i].w, frame_mode ? (c[i].h + 1) / 2 : c[i].h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int px[2][4], in[2];
            for (int i = 0; i < 2; i++) {
                int cx = (x * mh + x0 - c[i].x), cy = (y * mv + y0 - c[i].y);
                px[i][0] = px[i][1] = px[i][2] = px[i][3] = 0;
                in[i] = c[i].on && cx >= 0 && cy >= 0 && (cx /= c[i].magh) < c[i].w && (cy /= c[i].magv) < c[i].h;
                if (!in[i]) continue;
                if (frame_mode) cy >>= 1;
                uint32_t v = scar_gs_get(gs, c[i].psm, c[i].bp, c[i].bw, (cx + c[i].dbx) & 2047, (cy + c[i].dby) & 2047);
                if (scar_gs_psm_bits(c[i].psm) == 16) {
                    px[i][0] = (v & 31) << 3; px[i][1] = (v >> 5 & 31) << 3; px[i][2] = (v >> 10 & 31) << 3; px[i][3] = v >> 15 << 7;
                } else {
                    px[i][0] = v & 255; px[i][1] = v >> 8 & 255; px[i][2] = v >> 16 & 255;
                    px[i][3] = c[i].psm == GS_CT24 ? 0x80 : (int)(v >> 24);
                }
            }
            /* circuit 1 over circuit 2 or the background colour */
            int alpha = in[0] ? (d->pmode >> 5 & 1 ? (int)BITS(d->pmode, 8, 8) : px[0][3] >= 0x80 ? 255 : px[0][3] * 2) : 0;
            int slbg = d->pmode >> 7 & 1;
            if (in[0] && !c[1].on && !slbg) alpha = 255;    /* circuit 1 alone: shown as it is */
            uint8_t *o = rgb + 3 * ((size_t)y * w + x);
            for (int k = 0; k < 3; k++) {
                int under = slbg || !in[1] ? (int)(d->bgcolor >> (8 * k) & 255) : px[1][k];
                o[k] = (uint8_t)(alpha == 255 ? px[0][k] : (px[0][k] * alpha + under * (255 - alpha)) / 255);
            }
        }
    *pw = w;
    *ph = h;
    return 1;
}

int scar_gs_write_ppm(const char *path, const uint8_t *rgb, int w, int h)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t n = (size_t)w * h * 3;
    int ok = fprintf(f, "P6\n%d %d\n255\n", w, h) > 0 && fwrite(rgb, 1, n, f) == n;
    return fclose(f) == 0 && ok ? 0 : -1;
}

int scar_gs_write_bmp(const char *path, const uint8_t *rgb, int w, int h)
{
    uint8_t hd[54] = {'B', 'M'}, pad[3] = {0};
    int row = (w * 3 + 3) & ~3, ok;
    uint32_t v[] = {54u + (uint32_t)row * h, 0, 54, 40, (uint32_t)w, (uint32_t)h, 1 | 24 << 16, 0, (uint32_t)row * h};
    memcpy(hd + 2, v, sizeof v);
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    ok = fwrite(hd, 1, 54, f) == 54;
    for (int y = h - 1; y >= 0 && ok; y--) {
        for (int x = 0; x < w; x++) {
            const uint8_t *p = rgb + 3 * ((size_t)y * w + x);
            uint8_t bgr[3] = {p[2], p[1], p[0]};
            ok &= fwrite(bgr, 1, 3, f) == 3;
        }
        if (row > w * 3) ok &= fwrite(pad, 1, row - w * 3, f) == (size_t)(row - w * 3);
    }
    return fclose(f) == 0 && ok ? 0 : -1;
}

void scar_gs_report(const ScarGs *gs)
{
    const ScarGsStats *s = &gs->stats;
#define U(x) (unsigned long long)(x)
    scar_gfx_logf("GS: points %llu, lines %llu, line strips %llu, triangles %llu, strips %llu, fans %llu, sprites %llu; "
                  "%llu pixels\n", U(s->prims[0]), U(s->prims[1]), U(s->prims[2]), U(s->prims[3]), U(s->prims[4]),
                  U(s->prims[5]), U(s->prims[6]), U(s->pixels));
    scar_gfx_logf("GS: %llu uploads (%llu bytes), %llu moves, %llu downloads, %llu CLUT loads, SIGNAL %llu, FINISH %llu, "
                  "LABEL %llu\n", U(s->uploads), U(s->upload_bytes), U(s->moves), U(s->downloads), U(s->clut_loads),
                  U(s->signals), U(s->finishes), U(s->labels));
    if (s->bad_reg | s->bad_psm | s->bad_prim | s->bad_zte | s->aa1 | s->signal_overrun | s->hwreg_idle | s->move_bpp | s->bad_clut)
        scar_gfx_logf("GS UNSUPPORTED: registers %llu, formats %llu, primitive type %llu, ZTE=0 %llu, AA1 %llu, SIGNAL "
                      "overrun %llu, image bytes with no transfer %llu, move sizes %llu, CLUT formats %llu\n", U(s->bad_reg),
                      U(s->bad_psm), U(s->bad_prim), U(s->bad_zte), U(s->aa1), U(s->signal_overrun), U(s->hwreg_idle),
                      U(s->move_bpp), U(s->bad_clut));
#undef U
}
