/* test_gfx.c - standalone tests of scar_gs / scar_gif / scar_vif / scar_vu. Expected values are worked out by hand here,
 * not taken from the code under test. */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/scar_gif.h"
#include "../../src/scar_gs.h"
#include "../../src/scar_vif.h"
#include "../../src/scar_vu.h"

static int checks, fails;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d %s: ", __func__, __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define EQ(a, b) do { unsigned long long a_ = (a), b_ = (b); CHECK(a_ == b_, "%llx, expected %llx", a_, b_); } while (0)
static int logged;
static void quiet(const char *f, ...) { (void)f; logged++; }
static uint32_t rs = 12345;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static uint32_t fb(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

/* ================================================================ GS memory */
static const int psms[] = {GS_CT32, GS_CT24, GS_CT16, GS_CT16S, GS_T8, GS_T4, GS_T8H, GS_T4HL, GS_T4HH, GS_Z32, GS_Z24, GS_Z16, GS_Z16S};
#define NPSM 13
static void test_layout(void)
{
    static uint8_t seen[16384];
    for (int i = 0; i < NPSM; i++) {
        int p = psms[i], w = 64, h = 32, n = 2048, bw2 = 0;
        if (p == GS_CT16 || p == GS_CT16S || p == GS_Z16 || p == GS_Z16S) { h = 64; n = 4096; }
        if (p == GS_T8) { w = 128; h = 64; n = 8192; bw2 = 1; }
        if (p == GS_T4) { w = 128; h = 128; n = 16384; bw2 = 1; }
        memset(seen, 0, sizeof seen);
        int bad = 0;
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            uint32_t a = scar_gs_addr(p, 0, 1 + bw2, x, y);
            if (a >= (uint32_t)n || seen[a]) bad++; else seen[a] = 1;
        }
        CHECK(!bad, "format %02x: %d addresses outside the page or used twice", p, bad);
        /* the pages of a 4-page-wide buffer follow one another, rows of pages too */
        int bw = 4 * (1 + bw2);
        EQ(scar_gs_addr(p, 0, bw, 3 * w, 0) - scar_gs_addr(p, 0, bw, 0, 0), 3 * n);
        EQ(scar_gs_addr(p, 0, bw, 5, h + 3) - scar_gs_addr(p, 0, bw, 5, 3), 4 * n);
        EQ(scar_gs_addr(p, 32, bw, 7, 9), scar_gs_addr(p, 0, bw, 7, 9) + n);
    }
    /* spot values: second pixel, second row, second block across and down */
    EQ(scar_gs_addr(GS_CT32, 0, 1, 1, 0), 1); EQ(scar_gs_addr(GS_CT32, 0, 1, 2, 0), 4); EQ(scar_gs_addr(GS_CT32, 0, 1, 0, 1), 2);
    EQ(scar_gs_addr(GS_CT32, 0, 1, 16, 0), 4 * 64); EQ(scar_gs_addr(GS_CT32, 0, 1, 0, 8), 2 * 64);
    EQ(scar_gs_addr(GS_Z32, 0, 1, 0, 0), 24 * 64); EQ(scar_gs_addr(GS_Z16S, 0, 1, 32, 0), 8 * 128);
    EQ(scar_gs_addr(GS_CT16, 0, 1, 0, 8), 128); EQ(scar_gs_addr(GS_CT16S, 0, 1, 32, 0), 16 * 128);
    EQ(scar_gs_addr(GS_T8, 0, 2, 0, 2), 33); EQ(scar_gs_addr(GS_T4, 0, 2, 0, 2), 65);
    EQ(scar_gs_addr(GS_CT32, 16383, 1, 63, 31) < (1u << 20), 1);
}

#define BB(sbp, sbw, spsm, dbp, dbw, dpsm) ((uint64_t)(sbp) | (uint64_t)(sbw) << 16 | (uint64_t)(spsm) << 24 | (uint64_t)(dbp) << 32 | (uint64_t)(dbw) << 48 | (uint64_t)(dpsm) << 56)
#define POS(sx, sy, dx, dy, dir) ((uint64_t)(sx) | (uint64_t)(sy) << 16 | (uint64_t)(dx) << 32 | (uint64_t)(dy) << 48 | (uint64_t)(dir) << 59)
#define WH(w, h) ((uint64_t)(w) | (uint64_t)(h) << 32)

static void upload(ScarGs *gs, int psm, uint32_t bp, uint32_t bw, int x, int y, int w, int h, const void *d, size_t n)
{
    scar_gs_write(gs, GSR_BITBLTBUF, BB(0, 0, 0, bp, bw, psm));
    scar_gs_write(gs, GSR_TRXPOS, POS(0, 0, x, y, 0));
    scar_gs_write(gs, GSR_TRXREG, WH(w, h));
    scar_gs_write(gs, GSR_TRXDIR, 0);
    scar_gs_image(gs, d, n);
}

static void test_transfer(void)
{
    ScarGs *gs = scar_gs_create();
    static uint8_t in[65536], out[65536];
    for (int i = 0; i < NPSM; i++) {
        int p = psms[i], bits = scar_gs_psm_bits(p), w = 48, h = 21;
        size_t n = (size_t)w * h * bits / 8;
        for (size_t k = 0; k < n; k++) in[k] = (uint8_t)rnd();
        memset(gs->mem, 0x5A, SCAR_GS_MEM_BYTES);
        /* the same data cut into uneven pieces */
        upload(gs, p, 64, 4, 5, 3, w, h, in, 7);
        for (size_t o = 7; o < n;) { size_t k = 1 + rnd() % 50; if (k > n - o) k = n - o; scar_gs_image(gs, in + o, k); o += k; }
        EQ(gs->trx.dir, 3);
        /* first pixel in the documented byte order */
        uint32_t want = bits == 4 ? in[0] & 15 : bits == 8 ? in[0] : bits == 16 ? in[0] | in[1] << 8 : in[0] | in[1] << 8 | in[2] << 16 | (bits == 32 ? (uint32_t)in[3] << 24 : 0);
        EQ(scar_gs_get(gs, p, 64, 4, 5, 3), want);
        memset(out, 0, sizeof out);
        scar_gs_write(gs, GSR_BITBLTBUF, BB(64, 4, p, 0, 0, 0));
        scar_gs_write(gs, GSR_TRXPOS, POS(5, 3, 0, 0, 0));
        scar_gs_write(gs, GSR_TRXDIR, 1);
        size_t got = 0;
        for (;;) { size_t k = scar_gs_read_fifo(gs, out + got, 16); if (!k) break; got += k; }
        EQ(got, n);
        CHECK(!memcmp(in, out, n), "format %02x read-back differs", p);
        memset(out, 0, sizeof out);
        EQ(scar_gs_store_image(gs, BB(64, 4, p, 0, 0, 0), POS(5, 3, 0, 0, 0), WH(w, h), out, sizeof out), n);
        CHECK(!memcmp(in, out, n), "format %02x stored image differs", p);
    }
    /* the high-nibble formats leave the 24-bit colour alone */
    scar_gs_put(gs, GS_CT32, 0, 1, 3, 3, 0x11223344); scar_gs_put(gs, GS_T4HL, 0, 1, 3, 3, 0xA); scar_gs_put(gs, GS_T4HH, 0, 1, 3, 3, 0xB);
    EQ(scar_gs_get(gs, GS_CT32, 0, 1, 3, 3), 0xBA223344);
    scar_gs_put(gs, GS_CT24, 0, 1, 3, 3, 0xFF778899); EQ(scar_gs_get(gs, GS_CT32, 0, 1, 3, 3), 0xBA778899);
    /* overlapping local moves need the direction asked for */
    for (int k = 0; k < 16; k++) scar_gs_put(gs, GS_CT32, 0, 1, k, 0, k);
    scar_gs_write(gs, GSR_BITBLTBUF, BB(0, 1, 0, 0, 1, 0)); scar_gs_write(gs, GSR_TRXREG, WH(12, 1));
    scar_gs_write(gs, GSR_TRXPOS, POS(0, 0, 2, 0, 2)); scar_gs_write(gs, GSR_TRXDIR, 2);
    for (int k = 0; k < 12; k++) EQ(scar_gs_get(gs, GS_CT32, 0, 1, k + 2, 0), k);
    /* a move from CT32's alpha to T8H of another place */
    scar_gs_put(gs, GS_CT32, 0, 1, 0, 0, 0x77000000);
    scar_gs_write(gs, GSR_BITBLTBUF, BB(0, 1, GS_T8H, 320, 2, GS_T8)); scar_gs_write(gs, GSR_TRXREG, WH(1, 1));
    scar_gs_write(gs, GSR_TRXPOS, 0); scar_gs_write(gs, GSR_TRXDIR, 2);
    EQ(scar_gs_get(gs, GS_T8, 320, 2, 0, 0), 0x77);
    EQ(gs->stats.move_bpp, 0);
    scar_gs_destroy(gs);
}

/* ================================================================ drawing helpers */
#define PRIM(t, iip, tme, fge, abe, fst) ((t) | (iip) << 3 | (tme) << 4 | (fge) << 5 | (abe) << 6 | (fst) << 8)
#define XYZ(x, y, z) ((uint64_t)((x) + 1024 * 16) | (uint64_t)((y) + 1024 * 16) << 16 | (uint64_t)(uint32_t)(z) << 32)
#define COL(r, g, b, a) ((uint64_t)(r) | (g) << 8 | (b) << 16 | (uint64_t)(a) << 24 | (uint64_t)0x3F800000 << 32)
#define TEX0(tbp, tbw, psm, tw, th, tcc, tfx) ((uint64_t)(tbp) | (uint64_t)(tbw) << 14 | (uint64_t)(psm) << 20 | (uint64_t)(tw) << 26 | (uint64_t)(th) << 30 | (uint64_t)(tcc) << 34 | (uint64_t)(tfx) << 35)
#define W(r, v) scar_gs_write(gs, r, v)
#define FBP 0
#define ZBPAGE 32
#define TBP 4096
static ScarGs *gsnew(int fpsm)
{
    ScarGs *gs = scar_gs_create();
    W(GSR_FRAME_1, 0 | 1 << 16 | (uint64_t)fpsm << 24);
    W(GSR_ZBUF_1, ZBPAGE | 0ull << 24);
    W(GSR_XYOFFSET_1, 1024 * 16 | (uint64_t)1024 * 16 << 32);
    W(GSR_SCISSOR_1, 63ull << 16 | 63ull << 48);
    W(GSR_TEST_1, 1 << 16 | 1 << 17);                  /* depth test: always */
    W(GSR_COLCLAMP, 1);
    return gs;
}
static uint32_t px(ScarGs *gs, int x, int y) { return scar_gs_get(gs, GS_CT32, FBP, 1, x, y); }
static uint32_t zx(ScarGs *gs, int x, int y) { return scar_gs_get(gs, GS_Z32, ZBPAGE * 32, 1, x, y); }
static void rect(ScarGs *gs, uint64_t prim, int x0, int y0, int x1, int y1, uint32_t z, uint64_t col)
{
    W(GSR_PRIM, prim); W(GSR_RGBAQ, col);
    W(GSR_XYZ2, XYZ(x0 * 16, y0 * 16, z)); W(GSR_XYZ2, XYZ(x1 * 16, y1 * 16, z));
}

static void test_coverage(void)
{
    ScarGs *gs = gsnew(GS_CT32);
    rect(gs, PRIM(6, 0, 0, 0, 0, 0), 2, 3, 5, 6, 77, COL(1, 2, 3, 4));
    int n = 0;
    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) if (px(gs, x, y) == 0x04030201) { n++; CHECK(x >= 2 && x < 5 && y >= 3 && y < 6, "at %d,%d", x, y); }
    EQ(n, 9); EQ(zx(gs, 4, 5), 77); EQ(zx(gs, 5, 5), 0);
    /* sub-pixel edges: 2.5 .. 4.5 covers columns 3 and 4 */
    W(GSR_PRIM, 6); W(GSR_RGBAQ, COL(9, 9, 9, 9)); W(GSR_XYZ2, XYZ(40, 160, 0)); W(GSR_XYZ2, XYZ(72, 176, 0));
    EQ(px(gs, 2, 10), 0); EQ(px(gs, 3, 10), 0x09090909); EQ(px(gs, 4, 10), 0x09090909); EQ(px(gs, 5, 10), 0);
    /* random triangle pairs over a quadrilateral, and closed fans: each covered pixel exactly once (additive blending) */
    W(GSR_ALPHA_1, 0 | 2 << 2 | 2 << 4 | 1 << 6 | (uint64_t)0x80 << 32);   /* Cs * 1 + Cd */
    int multi = 0, holes = 0;
    for (int it = 0; it < 300; it++) {
        memset(gs->mem, 0, 8192);
        int cx = 32 * 16 + rnd() % 64, cy = 16 * 16 + rnd() % 64, k = 3 + rnd() % 6;
        W(GSR_PRIM, PRIM(5, 0, 0, 0, 1, 0)); W(GSR_RGBAQ, COL(1, 0, 0, 0));
        W(GSR_XYZ2, XYZ(cx, cy, 0));
        int px0[9], py0[9];
        for (int i = 0; i <= k; i++) {
            double a = 6.283185307 * (i % k) / k;
            int rr = i == k ? 0 : 100 + (int)(rnd() % 130);
            if (i < k) { px0[i] = cx + (int)(rr * cos(a)); py0[i] = cy + (int)(rr * sin(a)); }
            W(GSR_XYZ2, XYZ(px0[i % k], py0[i % k], 0));
        }
        for (int y = 0; y < 32; y++) for (int x = 0; x < 64; x++) if ((px(gs, x, y) & 255) > 1) multi++;
        /* no hole along the spokes: the centre's surroundings are full */
        for (int y = cy / 16; y <= cy / 16 + 1; y++) for (int x = cx / 16; x <= cx / 16 + 1; x++) if (k >= 5 && !(px(gs, x, y) & 255)) holes++;
    }
    EQ(multi, 0); EQ(holes, 0);
    /* strip of a full rectangle: 4 vertices, every pixel once, right / bottom excluded */
    memset(gs->mem, 0, 8192);
    W(GSR_PRIM, PRIM(4, 0, 0, 0, 1, 0)); W(GSR_RGBAQ, COL(1, 0, 0, 0));
    W(GSR_XYZ2, XYZ(0, 0, 0)); W(GSR_XYZ2, XYZ(320, 0, 0)); W(GSR_XYZ2, XYZ(0, 160, 0)); W(GSR_XYZ2, XYZ(320, 160, 0));
    n = 0;
    for (int y = 0; y < 32; y++) for (int x = 0; x < 64; x++) { uint32_t v = px(gs, x, y) & 255; n += v; CHECK(v == (x < 20 && y < 10), "%u at %d,%d", v, x, y); }
    EQ(n, 200);
    /* ADC (XYZ3) advances the queue without drawing */
    uint64_t before = gs->stats.prims[4];
    W(GSR_PRIM, 4); W(GSR_XYZ2, 0); W(GSR_XYZ2, 0); W(GSR_XYZ3, 0); EQ(gs->stats.prims[4], before); W(GSR_XYZ2, 0); EQ(gs->stats.prims[4], before + 1);
    /* scissor, points, lines */
    memset(gs->mem, 0, 8192);
    W(GSR_SCISSOR_1, 1 | 2ull << 16 | 1ull << 32 | 1ull << 48);
    rect(gs, 6, 0, 0, 10, 10, 0, COL(5, 5, 5, 5));
    EQ(px(gs, 1, 1) && px(gs, 2, 1), 1); EQ(px(gs, 0, 1) | px(gs, 3, 1) | px(gs, 1, 0) | px(gs, 1, 2), 0);
    W(GSR_SCISSOR_1, 63ull << 16 | 63ull << 48);
    W(GSR_PRIM, 0); W(GSR_RGBAQ, COL(7, 0, 0, 0)); W(GSR_XYZ2, XYZ(20 * 16, 20 * 16, 0)); EQ(px(gs, 20, 20), 7);
    W(GSR_PRIM, 2); W(GSR_XYZ2, XYZ(0, 30 * 16, 0)); W(GSR_XYZ2, XYZ(8 * 16, 30 * 16, 0)); W(GSR_XYZ2, XYZ(8 * 16, 26 * 16, 0));
    n = 0; for (int y = 24; y < 32; y++) for (int x = 0; x < 16; x++) n += px(gs, x, y) == 7;
    EQ(n, 8 + 4 - 0);
    /* gouraud: exact ramp; flat: the last vertex's colour */
    W(GSR_PRIM, PRIM(3, 1, 0, 0, 0, 0));
    W(GSR_RGBAQ, COL(0, 0, 0, 0)); W(GSR_XYZ2, XYZ(0, 0, 0)); W(GSR_RGBAQ, COL(160, 0, 0, 0)); W(GSR_XYZ2, XYZ(160, 0, 1600));
    W(GSR_RGBAQ, COL(0, 0, 0, 0)); W(GSR_XYZ2, XYZ(0, 160, 0));
    for (int x = 0; x < 10; x++) { EQ(px(gs, x, 0), 16 * x); EQ(zx(gs, x, 0), 160 * x); }
    W(GSR_PRIM, 3); W(GSR_RGBAQ, COL(1, 0, 0, 0)); W(GSR_XYZ2, XYZ(0, 0, 0)); W(GSR_XYZ2, XYZ(160, 0, 0)); W(GSR_RGBAQ, COL(3, 0, 0, 0)); W(GSR_XYZ2, XYZ(0, 160, 0));
    EQ(px(gs, 1, 1), 3);
    scar_gs_destroy(gs);
}

static void test_pixel_ops(void)
{
    ScarGs *gs = gsnew(GS_CT32);
#define BG(c) do { W(GSR_ALPHA_1, 0); W(GSR_TEST_1, 3 << 16); rect(gs, 6, 0, 0, 4, 4, 100, c); } while (0)
#define ONE(prim, z, c) rect(gs, prim, 0, 0, 1, 1, z, c)
    const int AB = 1 << 6;
    /* (Cs - Cd) * As + Cd, As = 0x40 (one half) */
    BG(COL(100, 200, 0, 0x80)); W(GSR_ALPHA_1, 0 | 1 << 2 | 0 << 4 | 1 << 6);
    ONE(6 | AB, 0, COL(200, 100, 50, 0x40)); EQ(px(gs, 0, 0), 0x40000000 | 25 << 16 | 150 << 8 | 150);
    /* negative results: clamped, or wrapped with COLCLAMP = 0: (0 - Cs) * FIX + Cd */
    BG(COL(10, 20, 30, 0)); W(GSR_ALPHA_1, 2 | 0 << 2 | 2 << 4 | 1 << 6 | (uint64_t)0x80 << 32);
    ONE(6 | AB, 0, COL(20, 20, 20, 1)); EQ(px(gs, 0, 0), 0x01000000 | 10 << 16);
    BG(COL(10, 20, 30, 0)); W(GSR_ALPHA_1, 2 | 0 << 2 | 2 << 4 | 1 << 6 | (uint64_t)0x80 << 32); W(GSR_COLCLAMP, 0);
    ONE(6 | AB, 0, COL(20, 20, 20, 1)); EQ(px(gs, 0, 0), 0x01000000 | 10 << 16 | 0xF6); W(GSR_COLCLAMP, 1);
    /* destination alpha as the factor: Cs * Ad + 0 */
    BG(COL(0, 0, 0, 0x20)); W(GSR_ALPHA_1, 0 | 2 << 2 | 1 << 4 | 2 << 6); ONE(6 | AB, 0, COL(128, 64, 32, 0)); EQ(px(gs, 0, 0), 8 << 16 | 16 << 8 | 32);
    /* PABE: no blending for alpha < 0x80; FBA sets the top alpha bit */
    BG(COL(0, 0, 0, 0)); W(GSR_ALPHA_1, 2 | 2 << 2 | 0 << 4 | 1 << 6); W(GSR_PABE, 1); W(GSR_FBA_1, 1);
    ONE(6 | AB, 0, COL(5, 6, 7, 0x10)); EQ(px(gs, 0, 0), 0x90070605); BG(COL(0, 0, 0, 0)); W(GSR_ALPHA_1, 2 | 2 << 2 | 0 << 4 | 1 << 6);
    ONE(6 | AB, 0, COL(5, 6, 7, 0x90)); EQ(px(gs, 0, 0), 0x90000000); W(GSR_PABE, 0); W(GSR_FBA_1, 0);
    /* FBMASK */
    BG(COL(1, 2, 3, 4)); W(GSR_FRAME_1, 1 << 16 | (uint64_t)0xFF00FF00 << 32); ONE(6, 0, COL(0x11, 0x22, 0x33, 0x44)); W(GSR_FRAME_1, 1 << 16);
    EQ(px(gs, 0, 0), 0x04330211);
    /* depth: GEQUAL, GREATER, ZMSK */
    BG(COL(0, 0, 0, 0)); W(GSR_TEST_1, 1 << 16 | 2 << 17);
    ONE(6, 99, COL(1, 1, 1, 1)); EQ(px(gs, 0, 0), 0); ONE(6, 100, COL(1, 1, 1, 1)); EQ(px(gs, 0, 0), 0x01010101);
    W(GSR_TEST_1, 1 << 16 | 3 << 17); ONE(6, 100, COL(2, 2, 2, 2)); EQ(px(gs, 0, 0), 0x01010101);
    W(GSR_ZBUF_1, ZBPAGE | 1ull << 32); ONE(6, 101, COL(2, 2, 2, 2)); EQ(px(gs, 0, 0), 0x02020202); EQ(zx(gs, 0, 0), 100); W(GSR_ZBUF_1, ZBPAGE);
    W(GSR_TEST_1, 1 << 16); ONE(6, 500, COL(9, 9, 9, 9)); EQ(px(gs, 0, 0), 0x02020202);
    /* alpha test GREATER 0x40 with each AFAIL */
    for (int af = 0; af < 4; af++) {
        BG(COL(1, 1, 1, 1)); W(GSR_TEST_1, 1 | 6 << 1 | 0x40 << 4 | af << 12 | 1 << 16 | 1 << 17);
        ONE(6, 200, COL(8, 8, 8, 0x40));
        static const uint32_t c[4] = {0x01010101, 0x40080808, 0x01010101, 0x01080808}, z[4] = {100, 100, 200, 100};
        EQ(px(gs, 0, 0), c[af]); EQ(zx(gs, 0, 0), z[af]);
        ONE(6, 300, COL(8, 8, 8, 0x41)); EQ(px(gs, 0, 0), 0x41080808); EQ(zx(gs, 0, 0), 300);
    }
    /* destination alpha test, DATM = 1 */
    BG(COL(1, 1, 1, 0x7F)); W(GSR_TEST_1, 1 << 14 | 1 << 15 | 1 << 16 | 1 << 17); ONE(6, 0, COL(3, 3, 3, 3)); EQ(px(gs, 0, 0), 0x7F010101);
    BG(COL(1, 1, 1, 0x80)); W(GSR_TEST_1, 1 << 14 | 1 << 15 | 1 << 16 | 1 << 17); ONE(6, 0, COL(3, 3, 3, 3)); EQ(px(gs, 0, 0), 0x03030303);
    /* fog: F = 128 gives half way; F = 0 the fog colour */
    BG(COL(0, 0, 0, 0)); W(GSR_FOGCOL, 200 | 0 << 8 | 100 << 16); W(GSR_PRIM, 6 | 1 << 5); W(GSR_RGBAQ, COL(100, 50, 100, 1));
    W(GSR_XYZF2, XYZ(0, 0, 0) | 128ull << 56); W(GSR_XYZF2, XYZ(16, 16, 0) | 128ull << 56); EQ(px(gs, 0, 0), 0x01000000 | 100 << 16 | 25 << 8 | 150);
    W(GSR_XYZF2, XYZ(0, 0, 0)); W(GSR_XYZF2, XYZ(16, 16, 0)); EQ(px(gs, 0, 0), 0x01000000 | 100 << 16 | 200);
    /* PRMODECONT = 0: attributes from PRMODE, type still from PRIM */
    BG(COL(0, 0, 0, 0)); W(GSR_PRMODE, AB); W(GSR_PRMODECONT, 0); W(GSR_ALPHA_1, 0 | 2 << 2 | 2 << 4 | 2 << 6 | (uint64_t)0x40 << 32);
    ONE(6, 0, COL(100, 0, 0, 0)); EQ(px(gs, 0, 0), 50); W(GSR_PRMODECONT, 1); ONE(6, 0, COL(100, 0, 0, 0)); EQ(px(gs, 0, 0), 100);
    /* context 2 has its own registers */
    W(GSR_FRAME_1 + 1, 2 | 1 << 16); W(GSR_ZBUF_1 + 1, ZBPAGE | 1ull << 32); W(GSR_XYOFFSET_1 + 1, 1023 * 16 | (uint64_t)1024 * 16 << 32);
    W(GSR_SCISSOR_1 + 1, 63ull << 16 | 63ull << 48); W(GSR_TEST_1 + 1, 3 << 16); ONE(6 | 1 << 9, 0, COL(1, 2, 3, 4));
    EQ(scar_gs_get(gs, GS_CT32, 64, 1, 1, 0), 0x04030201); EQ(scar_gs_get(gs, GS_CT32, 64, 1, 0, 0), 0);
    scar_gs_destroy(gs);
    /* 16-bit frame: truncation, dithering, Z16 limits Z */
    gs = gsnew(GS_CT16); W(GSR_ZBUF_1, ZBPAGE | 2 << 24);
    ONE(6, 0x12345, COL(0xFF, 0x17, 0x08, 0x80)); EQ(scar_gs_get(gs, GS_CT16, 0, 1, 0, 0), 0x8000 | 1 << 10 | 2 << 5 | 31);
    EQ(scar_gs_get(gs, GS_Z16, ZBPAGE * 32, 1, 0, 0), 0xFFFF);
    W(GSR_DTHE, 1); W(GSR_DIMX, 4 | 3 << 4);          /* DM00 = -4, DM01 = 3 */
    rect(gs, 6, 0, 0, 2, 1, 0, COL(9, 5, 255, 0)); EQ(scar_gs_get(gs, GS_CT16, 0, 1, 0, 0), 31 << 10); EQ(scar_gs_get(gs, GS_CT16, 0, 1, 1, 0), 31 << 10 | 1 << 5 | 1);
    scar_gs_destroy(gs);
}

static void test_texture(void)
{
    ScarGs *gs = gsnew(GS_CT32);
    uint32_t t[64];
    for (int i = 0; i < 64; i++) t[i] = (uint32_t)(i * 4) | (uint32_t)(i / 8 * 32) << 8 | 0x80000000u;
    upload(gs, GS_CT32, TBP, 1, 0, 0, 8, 8, t, sizeof t);
#define SPR(u0, v0, u1, v1, w, h) do { W(GSR_UV, (u0) | (uint64_t)(v0) << 16); W(GSR_XYZ2, XYZ(0, 0, 0)); W(GSR_UV, (u1) | (uint64_t)(v1) << 16); W(GSR_XYZ2, XYZ((w) * 16, (h) * 16, 0)); } while (0)
    W(GSR_TEX0_1, TEX0(TBP, 1, GS_CT32, 3, 3, 1, 1));
    W(GSR_PRIM, PRIM(6, 0, 1, 0, 0, 1)); W(GSR_RGBAQ, COL(0x80, 0x80, 0x80, 0x80));
    SPR(0, 0, 128, 128, 8, 8);
    for (int i = 0; i < 64; i++) EQ(px(gs, i & 7, i >> 3), t[i]);
    /* the same by ST, over an odd width: 1:1 mapping must hit every texel exactly */
    W(GSR_PRIM, PRIM(6, 0, 1, 0, 0, 0)); W(GSR_ST, 0); W(GSR_XYZ2, XYZ(0, 0, 0)); W(GSR_ST, fb(0.875f) | (uint64_t)fb(0.875f) << 32); W(GSR_XYZ2, XYZ(7 * 16, 7 * 16, 0));
    for (int y = 0; y < 7; y++) for (int x = 0; x < 7; x++) EQ(px(gs, x, y), t[y * 8 + x]);
    /* perspective: Q = 2 with S, T doubled is the same picture */
    W(GSR_RGBAQ, (COL(0x80, 0x80, 0x80, 0x80) & 0xFFFFFFFF) | (uint64_t)fb(2) << 32); W(GSR_PRIM, PRIM(3, 0, 1, 0, 0, 0));
    W(GSR_ST, 0); W(GSR_XYZ2, XYZ(0, 0, 0)); W(GSR_ST, fb(2)); W(GSR_XYZ2, XYZ(128, 0, 0)); W(GSR_ST, (uint64_t)fb(2) << 32); W(GSR_XYZ2, XYZ(0, 128, 0));
    EQ(px(gs, 3, 2), t[2 * 8 + 3]);
    W(GSR_RGBAQ, COL(0x80, 0x80, 0x80, 0x80)); W(GSR_PRIM, PRIM(6, 0, 1, 0, 0, 1));
    /* bilinear: half a texel between 0 and 1: (0 + 4) / 2 = 2 */
    W(GSR_TEX1_1, 1 << 5 | 1 << 6); SPR(16, 8, 32, 24, 1, 1); EQ(px(gs, 0, 0) & 255, 2);
    SPR(24, 8, 40, 24, 1, 1); EQ(px(gs, 0, 0), t[1]);
    W(GSR_TEX1_1, 0);
    /* wrap modes at U = 9 (size 8), region clamp 2..5, region repeat (u & 3) | 4 */
    static const struct { int mode, u, want; } wr[] = {{0, 9, 1}, {1, 9, 7}, {2, 9, 5}, {2, 0, 2}, {3, 9, 5}, {3, 2, 6}};
    for (int i = 0; i < 6; i++) {
        int lo = wr[i].mode == 3 ? 3 : 2, hi = wr[i].mode == 3 ? 4 : 5;
        W(GSR_CLAMP_1, wr[i].mode | lo << 4 | hi << 14); SPR(wr[i].u * 16, 0, wr[i].u * 16 + 16, 16, 1, 1); EQ(px(gs, 0, 0), t[wr[i].want]);
    }
    W(GSR_CLAMP_1, 0);
    /* functions: texel (4 * 9 = 36, 32, 0, 0x80), fragment (0x40, 0x80, 0xFF, 0x20) */
    static const uint32_t want[4][2] = {{0x20 << 24 | 32 << 8 | 18, 0x20 << 24 | 32 << 8 | 18}, {0x20 << 24 | 32 << 8 | 36, 0x80000000 | 32 << 8 | 36},
                                        {0x20 << 24 | 32 << 16 | 64 << 8 | 50, 0xA0000000 | 32 << 16 | 64 << 8 | 50}, {0x20 << 24 | 32 << 16 | 64 << 8 | 50, 0x80000000 | 32 << 16 | 64 << 8 | 50}};
    for (int fx = 0; fx < 4; fx++) for (int tcc = 0; tcc < 2; tcc++) {
        W(GSR_TEX0_1, TEX0(TBP, 1, GS_CT32, 3, 3, tcc, fx)); W(GSR_RGBAQ, COL(0x40, 0x80, 0xFF, 0x20)); SPR(16, 16, 32, 32, 1, 1); EQ(px(gs, 0, 0), want[fx][tcc]);
    }
    /* CT16 and CT24 alpha expansion */
    uint16_t h[4] = {0x0000, 0x8000, 0x001F, 0xFC00};
    upload(gs, GS_CT16, TBP, 1, 0, 0, 4, 1, h, 8); W(GSR_TEX0_1, TEX0(TBP, 1, GS_CT16, 3, 3, 1, 1)); W(GSR_TEXA, 0x11 | 1 << 15 | 0x99ull << 32);
    SPR(0, 0, 64, 16, 4, 1); EQ(px(gs, 0, 0), 0); EQ(px(gs, 1, 0), 0x99000000); EQ(px(gs, 2, 0), 0x110000F8); EQ(px(gs, 3, 0), 0x99F80000);
    /* mipmap: LCM = 1, K = 1.0 -> level 1 (nearest) */
    uint32_t m1[16]; for (int i = 0; i < 16; i++) m1[i] = 0x80000000u + i;
    upload(gs, GS_CT32, TBP, 1, 0, 0, 8, 8, t, sizeof t); upload(gs, GS_CT32, TBP + 64, 1, 0, 0, 4, 4, m1, sizeof m1);
    W(GSR_TEX0_1, TEX0(TBP, 1, GS_CT32, 3, 3, 1, 1)); W(GSR_MIPTBP1_1, (TBP + 64) | 1 << 14); W(GSR_TEX1_1, 1 | 1 << 2 | 2 << 6 | 16ull << 32);
    SPR(0, 0, 128, 128, 4, 4); EQ(px(gs, 1, 1), m1[1 * 4 + 1]); W(GSR_TEX1_1, 0);
    scar_gs_destroy(gs);
}

static void test_clut(void)
{
    ScarGs *gs = gsnew(GS_CT32);
    uint32_t pal[256]; uint8_t idx[256];
    for (int i = 0; i < 256; i++) { pal[i] = 0x01000000u * (i ^ 0x5A) + i * 257; idx[i] = (uint8_t)i; }
    /* CSM1, 8 bits: entries 8-15 lie where 16-23 would */
    uint32_t mem[256]; for (int i = 0; i < 256; i++) { int b = i >> 3 & 3; mem[(i & 0xE7) | (b == 1 ? 16 : b == 2 ? 8 : b * 8)] = pal[i]; }
    upload(gs, GS_CT32, 8192, 1, 0, 0, 16, 16, mem, sizeof mem);
    upload(gs, GS_T8, TBP, 2, 0, 0, 16, 16, idx, 256);
#define CL(cbp, cpsm, csm, csa, cld) ((uint64_t)(cbp) << 37 | (uint64_t)(cpsm) << 51 | (uint64_t)(csm) << 55 | (uint64_t)(csa) << 56 | (uint64_t)(cld) << 61)
    W(GSR_TEX0_1, TEX0(TBP, 2, GS_T8, 4, 4, 1, 1) | CL(8192, 0, 0, 0, 1)); W(GSR_PRIM, PRIM(6, 0, 1, 0, 0, 1)); W(GSR_RGBAQ, COL(0, 0, 0, 0));
    SPR(0, 0, 256, 256, 16, 16);
    for (int i = 0; i < 256; i++) EQ(px(gs, i & 15, i >> 4), pal[i]);
    /* 4 bits at CSA 3, in each 4-bit format; CLD = 0 keeps the buffer */
    uint8_t n4[8]; for (int i = 0; i < 8; i++) n4[i] = (uint8_t)(2 * i | (2 * i + 1) << 4);
    static const int f4[3] = {GS_T4, GS_T4HL, GS_T4HH};
    for (int k = 0; k < 3; k++) {
        upload(gs, f4[k], TBP, k ? 1 : 2, 0, 0, 16, 1, n4, 8);
        W(GSR_TEX0_1, TEX0(TBP, k ? 1 : 2, f4[k], 4, 0, 1, 1) | CL(0, 0, 0, 3, 0)); SPR(0, 0, 256, 16, 16, 1);
        for (int i = 0; i < 16; i++) EQ(px(gs, i, 0), pal[48 + i]);
    }
    /* CLD 4 loads only when CBP changes */
    uint64_t loads = gs->stats.clut_loads;
    W(GSR_TEX0_1, TEX0(TBP, 2, GS_T4, 4, 0, 1, 1) | CL(8192, 0, 0, 0, 4)); W(GSR_TEX0_1, TEX0(TBP, 2, GS_T4, 4, 0, 1, 1) | CL(8192, 0, 0, 0, 4)); EQ(gs->stats.clut_loads, loads + 1);
    /* CSM2: a row of CT16 at COU 1, COV 2; TEX2 changes the CLUT fields alone */
    uint16_t p16[16]; for (int i = 0; i < 16; i++) p16[i] = (uint16_t)(0x8000 | i);
    upload(gs, GS_CT16, 9000, 2, 16, 2, 16, 1, p16, 32); upload(gs, GS_T4, TBP, 2, 0, 0, 16, 1, n4, 8); W(GSR_TEXCLUT, 2 | 1 << 6 | 2 << 12); W(GSR_TEXA, 0x80ull << 32);
    W(GSR_TEX2_1, (uint64_t)GS_T4 << 20 | CL(9000, 2, 1, 17, 1)); SPR(0, 0, 256, 16, 16, 1);
    for (int i = 0; i < 16; i++) EQ(px(gs, i, 0), 0x80000000u | i << 3);
    EQ(gs->reg[GSR_TEX0_1] & 0x3FFF, TBP);
    scar_gs_destroy(gs);
}

static void test_display(const char *dir)
{
    ScarGs *gs = scar_gs_create();
    int W0 = 638, H0 = 448, w = 0, h = 0;
    for (int y = 0; y < H0; y++) for (int x = 0; x < 640; x++) scar_gs_put(gs, GS_CT32, 0, 10, x, y, (uint32_t)(x & 255) | (uint32_t)(y & 255) << 8 | 0x80400000u);
    static uint8_t rgb[640 * 512 * 3];
    ScarGsDisplay d = {0};
    d.pmode = 2 | 1 << 5;
    d.dispfb2 = 0 | 10 << 9;
    d.display2 = 636 | 50 << 12 | 3 << 23 | (uint64_t)(W0 * 4 - 1) << 32 | (uint64_t)(H0 - 1) << 44;
    EQ(scar_gs_display(gs, &d, rgb, sizeof rgb, &w, &h), 1); EQ(w, W0); EQ(h, H0);
    int bad = 0;
    for (int y = 0; y < H0; y++) for (int x = 0; x < W0; x++) { uint8_t *p = rgb + 3 * (y * W0 + x); bad += p[0] != (x & 255) || p[1] != (y & 255) || p[2] != 0x40; }
    EQ(bad, 0);
    char path[512];
    snprintf(path, sizeof path, "%s/display.bmp", dir); EQ(scar_gs_write_bmp(path, rgb, w, h), 0);
    snprintf(path, sizeof path, "%s/display.ppm", dir); EQ(scar_gs_write_ppm(path, rgb, w, h), 0);
    FILE *f = fopen(path, "rb"); fseek(f, 0, SEEK_END); EQ(ftell(f), 15 + W0 * H0 * 3); fclose(f);
    /* interlaced FRAME mode: the buffer has half the lines */
    d.smode2 = 3; EQ(scar_gs_display(gs, &d, rgb, sizeof rgb, &w, &h), 1); EQ(rgb[3 * (100 * W0) + 1], 50);
    d.smode2 = 1;
    /* circuit 1 over 2 with ALP one half */
    for (int x = 0; x < 640; x++) scar_gs_put(gs, GS_CT32, 5120, 10, x, 0, 0x00000000);
    d.pmode = 3 | 1 << 5 | 0x80 << 8; d.dispfb1 = 160 | 10 << 9; d.display1 = d.display2;
    EQ(scar_gs_display(gs, &d, rgb, sizeof rgb, &w, &h), 1); EQ(rgb[3 * 200], 200 * 127 / 255);
    d.pmode = 0; EQ(scar_gs_display(gs, &d, rgb, sizeof rgb, &w, &h), 0);
    /* SIGNAL / FINISH / LABEL touch CSR only when written */
    EQ(gs->own_csr, 0); W(GSR_SIGNAL, 0x1234 | 0xFF00ull << 32); EQ(gs->own_csr, 1); EQ(gs->siglblid, 0x1200); W(GSR_FINISH, 0); EQ(gs->own_csr, 3);
    W(GSR_LABEL, 7 | 0xFFull << 32); EQ(gs->siglblid >> 32, 7);
    scar_gs_destroy(gs);
}

/* ================================================================ GIF */
static uint8_t pk[4096];
static uint32_t npk;
static void q(uint64_t lo, uint64_t hi) { memcpy(pk + 16 * npk, &lo, 8); memcpy(pk + 16 * npk + 8, &hi, 8); npk++; }
#define TAG(nloop, eop, pre, prim, flg, nreg) ((uint64_t)(nloop) | (uint64_t)(eop) << 15 | (uint64_t)(pre) << 46 | (uint64_t)(prim) << 47 | (uint64_t)(flg) << 58 | (uint64_t)(nreg) << 60)
static void gif_packet(void)                           /* every tag format, setting up and drawing a small picture */
{
    npk = 0;
    q(TAG(6, 0, 0, 0, 0, 1), 0xE);                     /* PACKED A+D */
    q(1 << 16, GSR_FRAME_1); q(ZBPAGE | 1ull << 32, GSR_ZBUF_1); q(63ull << 16 | 63ull << 48, GSR_SCISSOR_1); q(3 << 16, GSR_TEST_1); q(1, GSR_COLCLAMP); q(0, GSR_XYOFFSET_1);
    q(TAG(0, 0, 1, 7, 0, 3), 0x1);                     /* NLOOP = 0: nothing, PRE included */
    q(TAG(2, 0, 1, 6, 0, 3), 0x5F1);                   /* PACKED RGBAQ, NOP, XYZ2 with PRIM = sprite */
    q(0x11 | 0x22ull << 32, 0x33 | 0x44ull << 32); q(~0ull, ~0ull); q(0 | 0ull << 32, 5);
    q(0x55 | 0x66ull << 32, 0x77 | 0x88ull << 32); q(~0ull, ~0ull); q(4 * 16 | (uint64_t)(2 * 16) << 32, 5);
    q(TAG(1, 0, 0, 0, 1, 5), 0x51510);                 /* REGLIST, odd count: PRIM RGBAQ XYZ2 RGBAQ XYZ2 + padding */
    q(6, 0x01020304); q(8 * 16 | 8 * 16 << 16, 0x0A0B0C0D); q(9 * 16 | 9 * 16 << 16, 0xDEAD);
    q(TAG(4, 0, 0, 0, 0, 1), 0xE);
    q(BB(0, 0, 0, 1024, 1, GS_CT32), GSR_BITBLTBUF); q(0, GSR_TRXPOS); q(WH(4, 3), GSR_TRXREG); q(0, GSR_TRXDIR);
    q(TAG(3, 1, 0, 0, 2, 0), 0);                       /* IMAGE */
    for (int i = 0; i < 3; i++) q((uint64_t)(100 + 4 * i + 1) << 32 | (100 + 4 * i), (uint64_t)(100 + 4 * i + 3) << 32 | (100 + 4 * i + 2));
}
static void gif_verify(ScarGs *gs, int where)
{
    int ok = px(gs, 0, 0) == 0x88776655 && px(gs, 3, 1) == 0x88776655 && !px(gs, 4, 1) && !px(gs, 3, 2) && px(gs, 8, 8) == 0x0A0B0C0D && !px(gs, 9, 9);
    for (int i = 0; i < 12; i++) ok &= scar_gs_get(gs, GS_CT32, 1024, 1, i & 3, i >> 2) == 100u + i;
    CHECK(ok, "packet cut at %d", where);
}
static void test_gif(void)
{
    ScarGif g;
    gif_packet();
    for (uint32_t cut = 0; cut <= npk; cut++) {        /* every quadword; an unrelated PATH2 packet in the gap */
        ScarGs *gs = scar_gs_create();
        uint64_t other[4] = {TAG(1, 1, 0, 0, 0, 1), 0xE, 0x33, GSR_LABEL};
        scar_gif_init(&g, gs);
        scar_gif_feed(&g, 3, pk, cut); scar_gif_feed(&g, 2, other, 2); scar_gif_feed(&g, 3, pk + 16 * cut, npk - cut);
        gif_verify(gs, (int)cut); EQ(g.packets[3], 1); EQ(g.packets[2], 1); EQ(g.path[3].in_packet, 0); EQ(gs->stats.labels, 1);
        scar_gs_destroy(gs);
    }
    /* one quadword at a time */
    ScarGs *gs = scar_gs_create();
    scar_gif_init(&g, gs);
    for (uint32_t i = 0; i < npk; i++) scar_gif_feed(&g, 2, pk + 16 * i, 1);
    gif_verify(gs, -1); scar_gs_destroy(gs);
    /* PATH1 wrapping around the end of VU memory, stopping at EOP */
    gs = scar_gs_create(); scar_gif_init(&g, gs);
    static uint8_t vm[16384];
    memset(vm, 0xFF, sizeof vm);
    for (uint32_t i = 0; i < npk; i++) memcpy(vm + 16 * ((1020 + i) & 1023), pk + 16 * i, 16);
    scar_gif_path1(&g, vm, 1024, 1020); gif_verify(gs, -2); EQ(g.qwords[1], npk);
    /* PATH3 masked: a packet begun goes on, the next one waits */
    uint64_t lab[4] = {TAG(1, 1, 0, 0, 0, 1), 0xE, 5 | 0xFFull << 32, GSR_LABEL};
    scar_gif_feed(&g, 3, lab, 1); scar_gif_mask3(&g, 0, 1); scar_gif_feed(&g, 3, lab + 2, 1); EQ(gs->stats.labels, 1);
    scar_gif_feed(&g, 3, lab, 2); EQ(gs->stats.labels, 1); EQ(scar_gif_stat(&g), 0x42 | 2 << 24);
    scar_gif_mask3(&g, 0, 0); EQ(gs->stats.labels, 2); EQ(scar_gif_stat(&g), 0);
    /* PACKED ST's Q goes out with the next RGBAQ; ADC in XYZF2; every tag starts with Q = 1 */
    npk = 0; q(TAG(1, 1, 1, 3, 0, 3), 0x412); q(fb(0.5f) | (uint64_t)fb(0.25f) << 32, fb(4)); q(1, 2); q(16 | 32ull << 32, 7 << 4 | 1ull << 47 | 9ull << 36);
    scar_gif_feed(&g, 3, pk, npk);
    EQ(gs->reg[GSR_RGBAQ] >> 32, fb(4)); EQ(gs->vqn, 1); EQ(gs->vq[0].z, 7); EQ(gs->vq[0].f, 9); CHECK(gs->vq[0].q == 4 && gs->vq[0].t == 0.25f, "q %f", gs->vq[0].q);
    npk = 0; q(TAG(1, 1, 0, 0, 0, 1), 0x1); q(1, 2); scar_gif_feed(&g, 3, pk, npk); EQ(gs->reg[GSR_RGBAQ] >> 32, fb(1));
    scar_gif_free(&g); scar_gs_destroy(gs);
}

/* ================================================================ VIF */
static uint8_t micro[16384], vmem[16384];
static struct { int n, addr[64]; uint32_t top[64], itop[64]; int irqs, m3, nd; uint8_t d[4096]; } vl;
static void t_mscal(void *u, ScarVif *v, int a) { (void)u; vl.addr[vl.n] = a; vl.top[vl.n] = v->top; vl.itop[vl.n++] = v->itop; }
static void t_direct(void *u, const uint8_t *d, uint32_t n) { (void)u; memcpy(vl.d + vl.nd, d, 16 * n); vl.nd += 16 * n; }
static void t_mask(void *u, int on) { (void)u; vl.m3 = on; }
static void t_irq(void *u, ScarVif *v) { (void)u; (void)v; vl.irqs++; }
static ScarVif vif;
static void vifnew(void)
{
    scar_vif_free(&vif); scar_vif_init(&vif, 1, micro, sizeof micro, vmem, sizeof vmem);
    vif.mscal = t_mscal; vif.direct = t_direct; vif.mask3 = t_mask; vif.irq = t_irq;
    memset(vmem, 0xEE, sizeof vmem); memset(&vl, 0, sizeof vl);
}
#define VC(cmd, num, imm) ((uint32_t)(cmd) << 24 | (uint32_t)(num) << 16 | (uint32_t)(imm))
static uint32_t vw(int qw, int k) { uint32_t v; memcpy(&v, vmem + 16 * qw + 4 * k, 4); return v; }
static void feed(const uint32_t *w, int n) { EQ(scar_vif_feed(&vif, w, n), n); }

static void test_unpack(void)
{
    /* every format, signed and unsigned, before any STCYCL (CL = WL = 0): contiguous, the word count exact */
    for (int vn = 0; vn < 4; vn++) for (int vl_ = 0; vl_ < 4; vl_++) for (int usn = 0; usn < 2; usn++) {
        if (vl_ == 3 && vn != 3) continue;
        vifnew();
        uint8_t src[64]; uint32_t w[20];
        for (int i = 0; i < 64; i++) src[i] = (uint8_t)(rnd() | 0x80);
        int es = vl_ == 3 ? 2 : 4 >> vl_, comps = vl_ == 3 ? 1 : vn + 1, words = (es * comps * 3 + 3) / 4;
        w[0] = VC(0x60 | vn << 2 | vl_, 3, 7 | usn << 14); memcpy(w + 1, src, 4 * words); w[1 + words] = VC(4, 0, 0x155);
        feed(w, words + 2);
        EQ(vif.itops, 0x155);
        for (int i = 0; i < 3; i++) for (int k = 0; k < 4; k++) {
            uint32_t want;
            if (vl_ == 3) { uint16_t h; memcpy(&h, src + 2 * i, 2); want = k == 3 ? (h >> 15) << 7 : (h >> (5 * k) & 31u) << 3; }
            else {
                int c = vn == 0 ? 0 : vn == 1 ? k & 1 : k;
                if (vn == 2 && k == 3) continue;       /* not defined */
                const uint8_t *p = src + es * (comps * i + c); uint32_t x = 0; memcpy(&x, p, es);
                if (!usn && es == 2) x = (uint32_t)(int32_t)(int16_t)x;
                if (!usn && es == 1) x = (uint32_t)(int32_t)(int8_t)x;
                want = x;
            }
            EQ(vw(7 + i, k), want);
        }
        EQ(vw(10, 0), 0xEEEEEEEE); EQ(vw(6, 0), 0xEEEEEEEE);
    }
    /* skipping write CL 4 WL 2; address wrap; FLG adds TOPS */
    vifnew();
    uint32_t a[] = {VC(1, 0, 2 << 8 | 4), VC(0x60, 4, 1022), 1, 2, 3, 4};
    feed(a, 6); EQ(vw(1022, 0), 1); EQ(vw(1023, 3), 2); EQ(vw(0, 0), 0xEEEEEEEE); EQ(vw(2, 0), 3); EQ(vw(3, 0), 4);
    vifnew();
    uint32_t b[] = {VC(1, 0, 0x101), VC(3, 0, 100), VC(2, 0, 50), VC(0x60, 1, 0x8005), 9};
    feed(b, 5); EQ(vw(105, 0), 9);
    /* filling write CL 1 WL 3 with a mask: row 0 data, row 1 ROW, row 2 COL / protected; 2 of 6 vectors come from the data */
    vifnew();
    uint32_t c[] = {VC(1, 0, 3 << 8 | 1), VC(0x20, 0, 0), 0x00 | 0x55 << 8 | 0xEA << 16, VC(0x30, 0, 0), 10, 11, 12, 13, VC(0x31, 0, 0), 20, 21, 22, 23, VC(0x70, 6, 0), 1, 2, VC(4, 0, 3)};
    feed(c, 17); EQ(vif.itops, 3);
    for (int i = 0; i < 2; i++) { EQ(vw(3 * i, 2), 1 + i); EQ(vw(3 * i + 1, 0), 10); EQ(vw(3 * i + 1, 3), 13); EQ(vw(3 * i + 2, 0), 22); EQ(vw(3 * i + 2, 3), 0xEEEEEEEE); }
    /* the mask row stays at the 4th for longer cycles: WL = CL = 6 */
    vifnew();
    uint32_t e[] = {VC(1, 0, 0x606), VC(0x20, 0, 0), 0xFF000000, VC(0x70, 6, 0), 1, 2, 3, 4, 5, 6};
    feed(e, 10); EQ(vw(2, 0), 3); EQ(vw(3, 0), 0xEEEEEEEE); EQ(vw(5, 0), 0xEEEEEEEE);
    /* modes 1 (offset) and 2 (difference), V4-16 */
    vifnew();
    uint32_t f[] = {VC(1, 0, 0x101), VC(0x30, 0, 0), 100, 200, 300, 400, VC(5, 0, 1), VC(0x6D, 1, 0), 0x0002FFFF, 0x00040003, VC(5, 0, 2), VC(0x60, 2, 1), 5, 6};
    feed(f, 14); EQ(vw(0, 0), 99); EQ(vw(0, 1), 202); EQ(vw(0, 3), 404); EQ(vw(1, 0), 105); EQ(vw(2, 0), 111); EQ(vif.row[3], 411);
}

static void test_vif(void)
{
    /* double buffering */
    vifnew();
    uint32_t a[] = {VC(3, 0, 16), VC(2, 0, 100), VC(4, 0, 9), VC(0x14, 0, 5), VC(0x17, 0, 0), VC(0x15, 0, 6), VC(6, 0, 0x8000)};
    feed(a, 7); EQ(vl.n, 3); EQ(vl.top[0], 16); EQ(vl.top[1], 116); EQ(vl.top[2], 16); EQ(vl.itop[0], 9); EQ(vl.addr[0], 5); CHECK(vl.addr[1] == -1, "%d", vl.addr[1]);
    EQ(vif.tops, 116); EQ(vl.m3, 1); EQ(scar_vif_reg_read(&vif, 0) & VIF_STAT_DBF, VIF_STAT_DBF);
    /* a stream with all kinds of data, cut at every word: MPG, DIRECT off a quadword boundary, UNPACK */
    uint32_t s[64]; int n = 0;
    s[n++] = VC(0, 0, 0); s[n++] = VC(0x4A, 3, 2); for (int i = 0; i < 6; i++) s[n++] = 0xA0 + i;
    s[n++] = VC(0x50, 0, 2); for (int i = 0; i < 8; i++) s[n++] = 0xB0 + i;
    s[n++] = VC(0x51, 0, 1); for (int i = 0; i < 4; i++) s[n++] = 0xC0 + i;
    s[n++] = VC(0x6C, 2, 1); for (int i = 0; i < 8; i++) s[n++] = 0xD0 + i;
    s[n++] = VC(0x14, 0, 77);
    for (int cut = 0; cut <= n; cut++) {
        vifnew(); memset(micro, 0, sizeof micro);
        feed(s, cut); feed(s + cut, n - cut);
        uint32_t m[8], d[12]; memcpy(m, micro + 16, 32); memcpy(d, vl.d, 48);
        int ok = vl.n == 1 && vl.addr[0] == 77 && vl.nd == 48 && m[0] == 0xA0 && m[5] == 0xA5 && !m[6] && vw(1, 0) == 0xD0 && vw(2, 3) == 0xD7;
        for (int i = 0; i < 12; i++) ok &= d[i] == (i < 8 ? 0xB0u + i : 0xC0u + i - 8);
        CHECK(ok, "stream cut at word %d", cut);
    }
    /* an interrupt bit on a NOP: stop there, say how much was taken, go on after FBRST.STC */
    vifnew();
    uint32_t t[] = {VC(0x13, 0, 0), VC(7, 0, 0x42), 0x80000000, VC(4, 0, 0x11), VC(0x14, 0, 3)};
    EQ(scar_vif_feed(&vif, t, 5), 3); EQ(vif.stalled, 1); EQ(vl.irqs, 1); EQ(vl.n, 0);
    EQ(scar_vif_reg_read(&vif, 0) & 0xFFF, VIF_STAT_INT | VIF_STAT_VIS | VIF_STAT_MRK); EQ(scar_vif_reg_read(&vif, 0x30), 0x42); EQ(scar_vif_reg_read(&vif, 0x80), 0x80000000);
    EQ(scar_vif_feed(&vif, t + 3, 2), 0);
    scar_vif_reg_write(&vif, 0x30, 0xFFFF); EQ(scar_vif_reg_read(&vif, 0) & VIF_STAT_MRK, 0);
    scar_vif_reg_write(&vif, 0x10, 8); EQ(vif.stalled, 0); EQ(scar_vif_reg_read(&vif, 0), 0);
    EQ(scar_vif_feed(&vif, t + 3, 2), 2); EQ(vl.n, 1); EQ(vl.itop[0], 0x11);
    /* on a code with data: after its data. The DMA entry keeps the rest, twice in a row */
    vifnew();
    uint32_t u[] = {0x80000000 | VC(0x60, 1, 0), 123, VC(4, 0, 1), 0x80000000, VC(0x14, 0, 9)};
    EQ(scar_vif_dma(&vif, u, 5), 0); EQ(vw(0, 0), 123); EQ(vif.itops, 0); EQ(scar_vif_dma(&vif, a, 5), 0);
    scar_vif_reg_write(&vif, 0x10, 8); EQ(vif.stalled, 1); EQ(vif.itops, 1); EQ(vl.n, 0); EQ(vl.irqs, 2);
    scar_vif_reg_write(&vif, 0x10, 8); EQ(vif.stalled, 0); EQ(vl.n, 3); EQ(vl.addr[0], 9); EQ(vl.addr[1], 5); EQ(vif.pend_n, 0);
    /* MARK with the bit: an interrupt but no stop. ERR.MII hides the bit */
    vifnew(); uint32_t k = 0x80000000 | VC(7, 0, 1); feed(&k, 1); EQ(vl.irqs, 1); EQ(vif.stalled, 0);
    scar_vif_reg_write(&vif, 0x20, 1); k = 0x80000000; feed(&k, 1); EQ(vl.irqs, 1); EQ(vif.stalled, 0);
    /* an undefined code: said aloud, ER1, stopped; ignored with ERR.ME1 */
    vifnew(); logged = 0; k = VC(0x3F, 0, 0); feed(&k, 1); EQ(vif.stalled, 1); EQ(vif.bad_code, 1); EQ(logged, 1); EQ(vif.stat & VIF_STAT_ER1, VIF_STAT_ER1);
    scar_vif_reg_write(&vif, 0x10, 8); scar_vif_reg_write(&vif, 0x20, 4); feed(&k, 1); EQ(vif.stalled, 0); EQ(logged, 1); EQ(vif.bad_code, 2);
}

/* ================================================================ VU: hand-assembled */
#define UNOP 0x000002FFu
#define LNOP 0x8000033Cu
#define X 8
#define Y 4
#define Z 2
#define WW 1
#define UP(op, d, ft, fs, fd) ((uint32_t)(d) << 21 | (ft) << 16 | (fs) << 11 | (fd) << 6 | (op))
#define US(c, d, ft, fs) UP(0x3C | ((c) & 3), d, ft, fs, (c) >> 2)
#define LS(c, d, it, is) (0x80000000u | UP(0x3C | ((c) & 3), d, it, is, (c) >> 2))
#define LI(op, it, is, id) (0x80000000u | UP(op, 0, it, is, id))
#define L7(op, d, it, is, imm) ((uint32_t)(op) << 25 | (uint32_t)(d) << 21 | (it) << 16 | (is) << 11 | ((imm) & 0x7FF))
#define IADDIU(it, is, imm) L7(8, ((imm) >> 11) & 15, it, is, imm)
#define ISUBIU(it, is, imm) L7(9, ((imm) >> 11) & 15, it, is, imm)
#define FSF(f) (f)
#define DIVX(fs, ft) LS(56, 0, ft, fs)                 /* Q = fs.x / ft.x */
#define WAITQ LS(59, 0, 0, 0)
#define E 0x40000000u
static ScarVu vu;
static int pcn;
static void vunew(int unit)
{
    memset(micro, 0, sizeof micro); memset(vmem, 0, sizeof vmem);
    scar_vu_init(&vu, unit, micro, unit ? 16384 : 4096, vmem, unit ? 16384 : 4096);
    pcn = 0;
}
static void I(uint32_t up, uint32_t lo) { memcpy(micro + 8 * pcn, &lo, 4); memcpy(micro + 8 * pcn + 4, &up, 4); pcn++; }
static int go(void) { I(UNOP | E, LNOP); I(UNOP, LNOP); return scar_vu_run(&vu, 0); }
static void setvf(int n, float x, float y, float z, float w) { float f[4] = {x, y, z, w}; memcpy(vu.r->vf[n], f, 16); }
static float vf(int n, int k) { float f; memcpy(&f, &vu.r->vf[n][k], 4); return f; }
#define VI vu.r->vi

static void test_vu_basic(void)
{
    vunew(1); setvf(1, 1, 2, 3, 4); setvf(2, 10, 20, 30, 40);
    I(UP(40, 15, 2, 1, 3), LNOP);                      /* ADD vf3, vf1, vf2 */
    I(UP(0x18 | 1, X | WW, 2, 1, 4), LNOP);            /* MULy.xw vf4, vf1, vf2y */
    I(US(42, 15, 2, 1), LNOP);                         /* MULA ACC, vf1, vf2 */
    I(UP(41, 15, 1, 1, 5), LNOP);                      /* MADD vf5, vf1, vf1 */
    I(US(46, 14, 2, 1), LNOP);                         /* OPMULA */
    I(UP(46, 14, 1, 2, 6), LNOP);                      /* OPMSUB vf6 = vf1 x vf2 */
    I(US(21, 15, 7, 1), LNOP);                         /* FTOI4 vf7, vf1 */
    I(US(17, 15, 8, 7), LNOP);                         /* ITOF4 vf8, vf7 */
    I(UP(43, 15, 2, 1, 9) | 0, LS(49, 15, 10, 1));     /* MAX; MR32 vf10, vf1 */
    EQ(go(), SCAR_VU_END);
    CHECK(vf(3, 0) == 11 && vf(3, 3) == 44, "ADD %f", vf(3, 0)); CHECK(vf(4, 0) == 20 && vf(4, 1) == 0 && vf(4, 3) == 80, "MULy");
    CHECK(vf(5, 0) == 11 && vf(5, 3) == 176, "MADD %f %f", vf(5, 0), vf(5, 3));
    CHECK(vf(6, 0) == 0 && vf(6, 1) == 0 && vf(6, 2) == 0, "cross product of parallel vectors"); EQ(vu.r->vf[7][2], 48); CHECK(vf(8, 2) == 3, "ITOF4"); CHECK(vf(9, 1) == 20, "MAX");
    CHECK(vf(10, 0) == 2 && vf(10, 3) == 1, "MR32"); EQ(VI[VUR_TPC], pcn);
    /* clamping, overflow and underflow with their MAC / status flags; VF00 is constant */
    vunew(1); vu.r->vf[1][0] = 0x7F800000; vu.r->vf[1][1] = 0x7F7FFFFF; vu.r->vf[1][2] = 0x00800000; vu.r->vf[1][3] = 0x80000001; vu.r->vf[2][0] = fb(1); vu.r->vf[2][1] = fb(-2); vu.r->vf[2][2] = fb(0.5f); vu.r->vf[2][3] = fb(3);
    I(UP(42, 15, 2, 1, 3), LNOP); I(UP(40, 15, 1, 1, 0), LNOP);
    I(UNOP, LNOP); I(UNOP, LNOP); I(UNOP, L7(0x1B, 0, 5, 0, 0)); /* FMOR vi5 = MAC | vi0: 4 after the MUL */
    go();
    EQ(vu.r->vf[3][0], 0x7F7FFFFF); EQ(vu.r->vf[3][1], 0xFF7FFFFF); EQ(vu.r->vf[3][2], 0); EQ(vu.r->vf[3][3], 0x80000000);
    EQ(VI[5], 0x4000 | 0x200 | 0x40 | 0x10 | 2 | 1); EQ(vu.r->vf[0][3], fb(1)); EQ(vu.r->vf[0][0], 0);
    EQ(VI[VUR_STATUS] & 0x3C0, 0x3C0);
    /* truncation: 1 + 2^-24 * 1.5 stays 1, and 1/3 is rounded down; the host's mode comes back */
    vunew(1); setvf(1, 1, 1.5f / 16777216, 3, 0); I(UP(1 | 0, X, 1, 1, 2), DIVX(1, 1)); I(UNOP, LS(56, 2 << 2 | 0, 1, 1)); I(UNOP, WAITQ); go();
    CHECK(vf(2, 0) == 1, "%.9g", vf(2, 0)); EQ(VI[VUR_Q], 0x3EAAAAAA); { volatile float a = 1, b = 3; CHECK(fb(a / b) == 0x3EAAAAAB, "host rounding not restored"); }
    /* loads, stores, address steps, integer lanes, wrap */
    vunew(1); { float d[8] = {1, 2, 3, 4, 5, 6, 7, 8}; memcpy(vmem + 16368, d, 16); memcpy(vmem, d + 4, 16); }
    I(UNOP, IADDIU(1, 0, 1023)); I(UNOP, LS(52, 15, 3, 1)); I(UNOP, L7(0, 15, 4, 1, 0)); I(UNOP, L7(1, Y, 1, 3, 9)); I(UNOP, L7(5, Z, 1, 0, 20)); I(UNOP, L7(4, Z, 2, 0, 20)); I(UNOP, LI(50, 3, 2, 31)); go();
    CHECK(vf(3, 0) == 1 && vf(4, 0) == 5, "LQI / LQ %f %f", vf(3, 0), vf(4, 0)); EQ(VI[1], 1024); EQ(VI[2], 1024); EQ(VI[3], 1023); { float y; memcpy(&y, vmem + 16 * 9 + 4, 4); CHECK(y == 2, "SQ %f", y); }
    /* a pair reads before it writes; the upper write wins; LOI is seen by the next pair */
    vunew(1); setvf(1, 1, 1, 1, 1); setvf(2, 7, 7, 7, 7); VI[VUR_I] = fb(100);
    I(UP(40, 15, 1, 1, 2), LS(48, 15, 3, 2)); I(UP(40, 15, 1, 1, 4), LS(48, 15, 4, 3)); I(UP(34, 15, 0, 1, 5) | 0x80000000, fb(50)); I(UP(34, 15, 0, 1, 6), LNOP); go();
    CHECK(vf(3, 0) == 7 && vf(2, 0) == 2 && vf(4, 0) == 2, "pair order"); CHECK(vf(5, 0) == 101 && vf(6, 0) == 51, "LOI %f %f", vf(5, 0), vf(6, 0));
    /* R register, MTIR / MFIR, EFU */
    vunew(1); setvf(1, 3, 4, 0, 0); vu.r->vf[2][0] = 0x1234FFFE; I(UNOP, LS(66, 0, 0, 2)); I(UNOP, LS(64, 15, 3, 0)); I(UNOP, LS(60, 0, 4, 2)); I(UNOP, LS(61, 15, 5, 4)); I(UNOP, LS(114, 0, 0, 1)); I(UNOP, LS(100, 15, 6, 0)); I(UNOP, LS(123, 0, 0, 0)); I(UNOP, LS(100, 15, 7, 0)); I(UNOP, LS(125, 1, 0, 1)); go();
    { uint32_t r = 0x34FFFE; r = ((r << 1) ^ (r >> 4 & 1) ^ (r >> 22 & 1)) & 0x7FFFFF; EQ(vu.r->vf[3][0], 0x3F800000 | r); }
    EQ(VI[4], 0xFFFE); EQ(vu.r->vf[5][0], 0xFFFFFFFE); CHECK(vf(6, 0) == 0 && vf(7, 0) == 5, "ELENG %f %f", vf(6, 0), vf(7, 0));
    { float p; memcpy(&p, &VI[VUR_P], 4); CHECK(fabsf(p - atanf(4)) < 1e-4f, "EATAN %f", p); }
    /* CLIP and its flag instructions */
    vunew(1); setvf(1, 5, -5, 0.5f, 1); I(US(31, 14, 1, 1), LNOP); I(UNOP, LNOP); I(UNOP, LNOP); I(UNOP, L7(0x1C, 0, 2, 0, 0)); I(UNOP, L7(0x1C, 0, 3, 0, 0)); I(UNOP, L7(0x12, 0, 0, 0, 8)); go();
    EQ(VI[2], 0); EQ(VI[3], 1 | 8); EQ(VI[1], 1); EQ(VI[VUR_CLIP], 9);
}

static void test_vu_timing(void)
{
    /* the MAC flag is visible 4 instructions after its FMAC, not 3 */
    for (int gap = 0; gap < 5; gap++) {
        vunew(1); setvf(1, -1, 1, 1, 1);
        I(UP(40, 15, 1, 1, 2), LNOP);
        for (int i = 0; i < gap; i++) I(UNOP, LNOP);
        I(UNOP, L7(0x1B, 0, 3, 0, 0)); go();
        EQ(VI[3], gap >= 3 ? 0x80 : 0);
    }
    /* interlock: using a result at once waits for it (3 stall cycles), and another lane does not */
    vunew(1); setvf(1, 1, 2, 3, 4); I(UP(40, X, 1, 1, 2), LNOP); I(UP(40, X, 2, 2, 3), LNOP); go(); CHECK(vf(3, 0) == 4, "%f", vf(3, 0)); EQ(vu.stall_cycles, 3);
    vunew(1); I(UP(40, X, 1, 1, 2), LNOP); I(UP(40, Y, 2, 2, 3), LNOP); go(); EQ(vu.stall_cycles, 0);
    /* Q: the old value until 7 cycles after DIV */
    for (int gap = 5; gap < 8; gap++) {
        vunew(1); setvf(1, 8, 0, 0, 0); setvf(2, 2, 0, 0, 0); VI[VUR_Q] = fb(100); setvf(4, 1, 1, 1, 1);
        I(UNOP, DIVX(1, 2));
        for (int i = 0; i < gap; i++) I(UNOP, LNOP);
        I(UP(28, 15, 0, 4, 3), LNOP); go();            /* MULq */
        CHECK(vf(3, 0) == (gap >= 6 ? 4 : 100), "gap %d: Q %f", gap, vf(3, 0));
    }
    /* WAITQ stops the whole pair: MULq beside it sees the finished division; so does one beside the next DIV */
    vunew(1); setvf(1, 8, 0, 0, 0); setvf(2, 2, 0, 0, 0); setvf(4, 1, 1, 1, 1); VI[VUR_Q] = fb(100);
    I(UNOP, DIVX(1, 2)); I(UP(28, 15, 0, 4, 3), WAITQ); I(UNOP, DIVX(2, 1)); I(UP(28, 15, 0, 4, 5), DIVX(1, 1)); go();
    CHECK(vf(3, 0) == 4, "WAITQ pair %f", vf(3, 0)); CHECK(vf(5, 0) == 0.25f, "DIV pair %f", vf(5, 0)); EQ(vu.stall_cycles, 6 + 6); EQ(VI[VUR_Q], fb(1));
    /* division by zero flags, sticky */
    vunew(1); setvf(1, 1, 0, 0, 0); I(UNOP, LS(56, 1 << 2, 1, 1)); I(UNOP, WAITQ); I(UNOP, L7(0x16, 1, 2, 0, 0x7FF)); go(); EQ(VI[2] & 0x30, 0x20); EQ(VI[VUR_STATUS] & 0xC00, 0x800); EQ(VI[VUR_Q], 0x7F7FFFFF);
    /* conditional branch right after an integer operation: the old value; one instruction later: the new one */
    for (int gap = 0; gap < 2; gap++) {
        vunew(1); I(UNOP, IADDIU(1, 0, 1)); if (gap) I(UNOP, LNOP);
        I(UNOP, L7(0x29, 0, 1, 0, 2)); I(UNOP, LNOP); I(UNOP, IADDIU(5, 0, 7)); go();    /* IBNE vi1, vi0: skips the IADDIU */
        EQ(VI[5], gap ? 0 : 7);
    }
    /* ... but right after a flag instruction: the new value. FMEQ (MAC 0 == vi0) sets vi1 = 1, FCAND too */
    static const uint32_t fl[6][2] = {{0x18, 1}, {0x12, 1}, {0x10, 0}, {0x16, 1}, {0x1C, 1}, {0x1B, 1}};
    for (int i = 0; i < 6; i++) {
        vunew(1); VI[VUR_CLIP] = 0xFF; VI[VUR_STATUS] = 1; VI[VUR_MAC] = i ? 5 : 0; VI[1] = i == 2;
        I(UNOP, L7(fl[i][0], 0, 1, 0, i == 2 ? 0 : 1)); I(UNOP, L7(0x29, 0, 1, 0, 2)); I(UNOP, LNOP); I(UNOP, IADDIU(5, 0, 7)); go();
        EQ(VI[1] != 0, fl[i][1]); EQ(VI[5], fl[i][1] ? 0 : 7);
    }
    /* ILW is interlocked, so the branch after it sees the loaded value */
    vunew(1); vmem[16 * 3] = 1; I(UNOP, L7(4, X, 1, 0, 3)); I(UNOP, L7(0x29, 0, 1, 0, 2)); I(UNOP, LNOP); I(UNOP, IADDIU(5, 0, 7)); go(); EQ(VI[5], 0); EQ(vu.stall_cycles, 3);
    /* delay slot, BAL link, JR back, a loop */
    vunew(1);
    I(UNOP, L7(0x21, 0, 15, 0, 4)); I(UNOP, IADDIU(2, 2, 1)); I(UNOP, IADDIU(3, 0, 9)); I(UNOP | E, LNOP); I(UNOP, LNOP);
    I(UNOP, L7(0x24, 0, 0, 15, 0)); I(UNOP, IADDIU(2, 2, 16)); EQ(scar_vu_run(&vu, 0), 0); EQ(VI[15], 2); EQ(VI[2], 17); EQ(VI[3], 9); EQ(VI[VUR_TPC], 5);
    /* the E bit's delay slot runs, and MSCNT goes on after it */
    vunew(1); I(UNOP | E, IADDIU(1, 0, 1)); I(UNOP, IADDIU(2, 0, 2)); I(UNOP | E, IADDIU(3, 0, 3)); I(UNOP, LNOP); scar_vu_run(&vu, 0); EQ(VI[2], 2); EQ(VI[3], 0); scar_vu_run(&vu, -1); EQ(VI[3], 3);
    /* D and T bits stop only when enabled */
    vunew(1); I(UNOP | 0x10000000, IADDIU(1, 0, 1)); EQ(go(), SCAR_VU_END); vu.de = 1; EQ(scar_vu_run(&vu, 0), SCAR_VU_DBIT); EQ(VI[VUR_TPC], 1);
    /* 211,000 instructions are a normal run; an endless loop is a loud error */
    vunew(1); I(UNOP, IADDIU(1, 0, 32000)); I(UNOP, ISUBIU(1, 1, 1)); for (int i = 0; i < 5; i++) I(UNOP, LNOP); I(UNOP, L7(0x2D, 0, 0, 1, -7)); I(UNOP, LNOP);
    EQ(go(), SCAR_VU_END); CHECK(vu.max_steps > 211000 && !vu.runaway, "%llu steps", (unsigned long long)vu.max_steps);
    vunew(1); I(UNOP, L7(0x20, 0, 0, 0, -1)); I(UNOP, LNOP); logged = 0; EQ(scar_vu_run(&vu, 0), SCAR_VU_RUNAWAY); EQ(logged, 1); EQ(vu.runaway, 1);
}

static uint32_t kicked[8]; static int nkick; static uint32_t kick_word;
static void t_kick(void *u, ScarVu *v, uint32_t q) { (void)u; kicked[nkick++] = q; memcpy(&kick_word, v->mem + 16 * q, 4); }
static void test_vu_rest(void)
{
    /* XGKICK sees the store of the instruction after it, not of the one after that; XTOP / XITOP */
    vunew(1); vu.xgkick = t_kick; vu.top = 33; vu.itop = 44; nkick = 0;
    I(UNOP, IADDIU(1, 0, 5)); I(UNOP, IADDIU(2, 0, 6)); I(UNOP, LS(108, 0, 0, 1)); I(UNOP, L7(5, X, 2, 1, 0)); I(UNOP, L7(5, X, 1, 1, 0)); I(UNOP, LS(104, 0, 7, 0)); I(UNOP, LS(105, 0, 8, 0)); go();
    EQ(nkick, 1); EQ(kicked[0], 5); EQ(kick_word, 6); EQ(VI[7], 33); EQ(VI[8], 44);
    vunew(1); vu.xgkick = t_kick; nkick = 0; I(UNOP | E, LNOP); I(UNOP, LS(108, 0, 0, 0)); scar_vu_run(&vu, 0); EQ(nkick, 1);
    /* VU0: 4 KB memories, the caller's registers, the window onto VU1's registers */
    static ScarVu v1; static uint8_t m1[16384], d1[16384]; static ScarVuRegs ctx;
    scar_vu_init(&v1, 1, m1, 16384, d1, 16384); vunew(0); vu.r = &ctx; vu.vu1 = &v1; memset(&ctx, 0, sizeof ctx);
    ctx.vf[0][0] = 0xDEAD; ctx.vf[1][2] = fb(6); v1.r->vf[9][1] = fb(3); v1.r->vi[4] = 0x77;
    I(UNOP, IADDIU(1, 0, 0x400)); I(UNOP, L7(0, 15, 2, 1, 9)); I(UNOP, L7(1, Z, 1, 1, 10)); I(UNOP, L7(4, X, 3, 1, 0x24)); I(UNOP, L7(1, Z, 0, 1, 257)); go();
    CHECK(vf(2, 1) == 3, "window read %f", vf(2, 1)); EQ(v1.r->vf[10][2], fb(6)); EQ(ctx.vi[3], 0x77); { uint32_t x; memcpy(&x, vmem + 16 + 8, 4); EQ(x, fb(6)); }
    /* the window's layout: VF at 16 n, VI at 0x200 + 16 n; R keeps its exponent */
    scar_vu_window_write(&v1, 0x200 + 16 * 20, 0x12345678); EQ(v1.r->vi[VUR_R], 0x3F800000 | 0x345678); EQ(scar_vu_window_read(&v1, 16 * 10 + 8), fb(6));
    /* undefined instructions are said aloud */
    vunew(1); logged = 0; I(UP(48, 0, 0, 0, 0), 0x06000000); go(); EQ(vu.bad_op, 2); CHECK(logged == 1, "%d", logged);
}

/* every arithmetic opcode of the upper unit by its formula, with values whose results are exact */
static float fop(int k, float acc, float a, float b)
{
    switch (k) { case 0: return a + b; case 1: return a - b; case 2: return acc + a * b; case 3: return acc - a * b;
                 case 4: return a > b ? a : b; case 5: return a < b ? a : b; default: return a * b; }
}
static void test_vu_table(void)
{
    enum { ADD, SUB, MADD, MSUB, MAX, MINI, MUL };
    static const struct { int op, k, src; } u[] = {     /* src 0-3 broadcast lane (op + lane), 4 vector, 5 Q, 6 I */
        {0, ADD, 0}, {4, SUB, 0}, {8, MADD, 0}, {12, MSUB, 0}, {16, MAX, 0}, {20, MINI, 0}, {24, MUL, 0},
        {28, MUL, 5}, {29, MAX, 6}, {30, MUL, 6}, {31, MINI, 6}, {32, ADD, 5}, {33, MADD, 5}, {34, ADD, 6}, {35, MADD, 6},
        {36, SUB, 5}, {37, MSUB, 5}, {38, SUB, 6}, {39, MSUB, 6}, {40, ADD, 4}, {41, MADD, 4}, {42, MUL, 4}, {43, MAX, 4}, {44, SUB, 4}, {45, MSUB, 4}, {47, MINI, 4}};
    static const float a[4] = {1.5f, -2, 3, -4.25f}, b[4] = {2, 0.5f, -8, 5}, acc[4] = {10, 20, -30, 40};
    for (size_t i = 0; i < sizeof u / sizeof *u; i++) for (int lane = 0; lane < (u[i].src ? 1 : 4); lane++) for (int toacc = 0; toacc < 2; toacc++) {
        if (toacc && (u[i].k == MAX || u[i].k == MINI)) continue;
        int op = u[i].op + lane;
        vunew(1); setvf(1, a[0], a[1], a[2], a[3]); setvf(2, b[0], b[1], b[2], b[3]); memcpy(vu.r->acc, acc, 16);
        VI[VUR_Q] = fb(0.25f); VI[VUR_I] = fb(-3);
        I(toacc ? US(op, 11, 2, 1) : UP(op, 11, 2, 1, 3), LNOP); go();
        for (int k = 0; k < 4; k++) {
            float s = u[i].src == 4 ? b[k] : u[i].src == 5 ? 0.25f : u[i].src == 6 ? -3 : b[lane], got;
            float want = k == 1 ? (toacc ? acc[1] : 0) : fop(u[i].k, acc[k], a[k], s);
            if (toacc) memcpy(&got, &vu.r->acc[k], 4); else got = vf(3, k);
            CHECK(got == want, "upper op %d acc %d lane %d: %g, expected %g", op, toacc, k, got, want);
        }
    }
    /* conversions and ABS */
    static const int sh[4] = {0, 4, 12, 15};
    for (int i = 0; i < 4; i++) {
        vunew(1); setvf(1, 2.75f, -2.75f, 1e20f, -1e20f); vu.r->vf[2][0] = (uint32_t)(-3 << sh[i]);
        I(US(20 + i, 15, 3, 1), LNOP); I(US(16 + i, 15, 4, 2), LNOP); I(US(29, 15, 5, 1), LNOP); go();
        EQ(vu.r->vf[3][0], (uint32_t)(int32_t)(2.75 * (1 << sh[i]))); EQ(vu.r->vf[3][1], (uint32_t)(int32_t)(-2.75 * (1 << sh[i])));
        EQ(vu.r->vf[3][2], 0x7FFFFFFF); EQ(vu.r->vf[3][3], 0x80000000); CHECK(vf(4, 0) == -3, "ITOF %d: %f", sh[i], vf(4, 0)); CHECK(vf(5, 1) == 2.75f, "ABS");
    }
    /* integer operations: 9 and 5 */
    static const struct { int op; uint32_t want; } in[] = {{48, 14}, {49, 4}, {50, 9 + 5}, {52, 9 & 5}, {53, 9 | 5}};
    for (int i = 0; i < 5; i++) { vunew(1); VI[1] = 9; VI[2] = 5; I(UNOP, in[i].op == 50 ? LI(50, 3, 1, 5) : LI(in[i].op, 2, 1, 3)); go(); EQ(VI[3], in[i].want); }
    vunew(1); VI[1] = 3; I(UNOP, ISUBIU(2, 1, 5)); go(); EQ(VI[2], 0xFFFE);
    /* the branches on -1, 0, 1 and on equality */
    static const struct { int op; int neg, zero, pos; } br[] = {{0x2C, 1, 0, 0}, {0x2D, 0, 0, 1}, {0x2E, 1, 1, 0}, {0x2F, 0, 1, 1}, {0x28, 0, 1, 0}, {0x29, 1, 0, 1}};
    for (int i = 0; i < 6; i++) for (int v = -1; v < 2; v++) {
        vunew(1); VI[1] = v & 0xFFFF; I(UNOP, L7(br[i].op, 0, 0, 1, 2)); I(UNOP, LNOP); I(UNOP, IADDIU(5, 0, 7)); go();
        EQ(VI[5], (v < 0 ? br[i].neg : v ? br[i].pos : br[i].zero) ? 0 : 7);
    }
    vunew(1); VI[1] = 4; I(UNOP, L7(0x25, 0, 9, 1, 0)); I(UNOP, LNOP); I(UNOP, IADDIU(5, 0, 7)); I(UNOP, LNOP); go(); EQ(VI[9], 2); EQ(VI[5], 0);   /* JALR */
    /* moves and memory */
    vunew(1); setvf(1, 1, 2, 3, 4); VI[1] = 8; VI[2] = 3; VI[4] = 0x1234;
    I(UNOP, LS(48, X | WW, 3, 1)); I(UNOP, LS(53, 15, 1, 1)); I(UNOP, LS(55, 15, 1, 1)); I(UNOP, LS(54, 15, 5, 1)); I(UNOP, LS(63, Y, 4, 2)); I(UNOP, LS(62, Y, 6, 2)); go();
    EQ(VI[6], 0x1234); CHECK(vf(3, 0) == 1 && vf(3, 1) == 0 && vf(3, 3) == 4, "MOVE.xw"); EQ(VI[1], 7); EQ(vw(8, 3), fb(4)); EQ(vu.r->vf[5][3], 0);
    /* flag instructions */
    static const struct { int op, imm; uint32_t want; } fi[] = {     /* status 0x0C5, clip 0xABCDEF, vi4 = 0x21 against MAC 0x21 */
        {0x14, 0x0C5, 1}, {0x14, 0x0C4, 0}, {0x16, 0x0F0, 0x0C0}, {0x17, 0x002, 0x0C7}, {0x18, 0, 1}, {0x1A, 0, 0x21}, {0x1B, 0, 0x21}, {0x1C, 0, 0xDEF}};
    for (int i = 0; i < 8; i++) {
        vunew(1); VI[VUR_STATUS] = 0x0C5; VI[VUR_CLIP] = 0xABCDEF; VI[VUR_MAC] = 0x21; VI[4] = 0x21;
        I(UNOP, L7(fi[i].op, 0, 3, fi[i].op >= 0x18 && fi[i].op < 0x1C ? 4 : 0, fi[i].imm)); go();
        CHECK(VI[3] == fi[i].want, "flag op %02x: %x, expected %x", fi[i].op, VI[3], fi[i].want);
    }
#define L24(op, v) ((uint32_t)(op) << 25 | (v))
    static const struct { int op; uint32_t v, want; } fc[] = {{0x10, 0xABCDEF, 1}, {0x10, 0xABCDEE, 0}, {0x12, 0x000010, 0}, {0x12, 0x000001, 1}, {0x13, 0x543210, 1}, {0x13, 0x543200, 0}};
    for (int i = 0; i < 6; i++) { vunew(1); VI[VUR_CLIP] = 0xABCDEF; I(UNOP, L24(fc[i].op, fc[i].v)); go(); CHECK(VI[1] == fc[i].want, "clip op %02x %06x: %x", fc[i].op, fc[i].v, VI[1]); }
    vunew(1); I(UNOP, L24(0x11, 0x123456)); go(); EQ(VI[VUR_CLIP], 0x123456);
    vunew(1); VI[VUR_STATUS] = 0xFFF; I(UNOP, L7(0x15, 0, 0, 0, 0x40)); go(); EQ(VI[VUR_STATUS] & 0xFC0, 0x40);
    /* SQRT, RSQRT, and the elementary functions of (0.5, 2, 1, 4) */
    vunew(1); setvf(1, 9, 4, 0, 0); I(UNOP, LS(57, 0, 1, 0)); I(UNOP, WAITQ); go(); EQ(VI[VUR_Q], fb(3));
    vunew(1); setvf(1, 9, 4, 0, 0); I(UNOP, LS(58, 1 << 2, 1, 1)); I(UNOP, WAITQ); go(); EQ(VI[VUR_Q], fb(4.5f));
    static const struct { int op, f; double want; } ef[] = {
        {112, 14, 5.25}, {113, 14, 1 / 5.25}, {114, 14, 2.29128785}, {115, 14, 0.43643578}, {116, 12, 1.32581766}, {117, 10, 1.10714872}, {118, 15, 7.5},
        {120, 3, 2}, {121, 3, 0.5}, {122, 3, 0.25}, {124, 0, 0.47942554}, {125, 0, 0.46364761}, {126, 0, 0.60653066}};
    for (int i = 0; i < 13; i++) {
        vunew(1); setvf(1, 0.5f, 2, 1, 4); I(UNOP, LS(ef[i].op, ef[i].f, 0, 1)); I(UNOP, LS(123, 0, 0, 0)); go();
        float p; memcpy(&p, &VI[VUR_P], 4); CHECK(fabs(p - ef[i].want) < 2e-5, "EFU op %d: %.7f, expected %.7f", ef[i].op, p, ef[i].want);
    }
}

/* VIF -> VU -> XGKICK -> GIF -> GS, all connected */
static ScarGif e_gif;
static void e_mscal(void *u, ScarVif *v, int a) { (void)u; vu.top = v->top; vu.itop = v->itop; scar_vu_run(&vu, a); }
static void e_kick(void *u, ScarVu *v, uint32_t q) { (void)u; scar_gif_path1(&e_gif, v->mem, 1024, q); }
static void test_chain(void)
{
    ScarGs *gs = scar_gs_create();
    scar_gif_init(&e_gif, gs); vunew(1); vu.xgkick = e_kick; vifnew(); memset(vmem, 0, sizeof vmem); vif.mscal = e_mscal;
    gif_packet();
    uint32_t s[512]; int n = 0;
    s[n++] = VC(0x4A, 3, 0);
    s[n++] = LS(104, 0, 1, 0); s[n++] = UNOP; s[n++] = LS(108, 0, 0, 1); s[n++] = UNOP | E; s[n++] = LNOP; s[n++] = UNOP;
    s[n++] = VC(3, 0, 200); s[n++] = VC(2, 0, 300); s[n++] = VC(0x6C, npk, 0x8000); memcpy(s + n, pk, 16 * npk); n += 4 * npk; s[n++] = VC(0x14, 0, 0);
    feed(s, n); gif_verify(gs, -3); EQ(e_gif.packets[1], 1);
    scar_gs_destroy(gs);
}

int main(int argc, char **argv)
{
    scar_gfx_logf = quiet;
    static const struct { const char *n; void (*f)(void); } t[] = {
        {"memory layouts", test_layout}, {"transfers", test_transfer}, {"coverage", test_coverage}, {"pixel operations", test_pixel_ops},
        {"textures", test_texture}, {"CLUT", test_clut}, {"GIF", test_gif}, {"UNPACK", test_unpack}, {"VIF", test_vif},
        {"VU instructions", test_vu_basic}, {"VU opcode table", test_vu_table}, {"VU timing", test_vu_timing}, {"VU kicks, VU0, window", test_vu_rest}, {"VIF to GS", test_chain}};
    for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
        int c = checks, f = fails;
        t[i].f();
        printf("%-24s %6d checks, %d failed\n", t[i].n, checks - c, fails - f);
    }
    int c = checks, f = fails;
    test_display(argc > 1 ? argv[1] : ".");
    printf("%-24s %6d checks, %d failed\n", "read-out, events", checks - c, fails - f);
    printf("TOTAL %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
