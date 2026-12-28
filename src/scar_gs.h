/* scar_gs.h - software reference of the PS2's Graphics Synthesizer: local memory with its real layouts, transfers, CLUT,
 * vertex queue, drawing, and the read-out circuits. Correctness before speed.
 *
 * The seam for a GPU back-end is ScarGsBackend: every finished primitive arrives there as final vertices plus the
 * decoded drawing state. The default back-end is scar_gs_soft_draw (this file's rasteriser).
 *
 * The page / block / column tables were taken from ff12_gs.c of the ffxii-vita pack (PS2RC licence 1.2, by Handsome-B,
 * on SandstoneDev's PS2RC); the rest is written for this project. */
#ifndef SCAR_GS_H
#define SCAR_GS_H

#include <stddef.h>
#include <stdint.h>

/* ---------------------------------------------------------------- log shared by scar_gs / gif / vif / vu
   A pack points it at hle_logf. Default: stderr. */
extern void (*scar_gfx_logf)(const char *fmt, ...);
/* something unsupported or wrong: said aloud the first time, counted always (the counters are in the reports) */
#define SCAR_LOUD(counter, ...) do { if ((counter)++ == 0) scar_gfx_logf(__VA_ARGS__); } while (0)

/* ---------------------------------------------------------------- pixel formats */
enum {
    GS_CT32 = 0x00, GS_CT24 = 0x01, GS_CT16 = 0x02, GS_CT16S = 0x0A, GS_T8 = 0x13, GS_T4 = 0x14, GS_T8H = 0x1B,
    GS_T4HL = 0x24, GS_T4HH = 0x2C, GS_Z32 = 0x30, GS_Z24 = 0x31, GS_Z16 = 0x32, GS_Z16S = 0x3A
};
#define SCAR_GS_MEM_BYTES (4u * 1024 * 1024)

/* general registers (GIF A+D addresses) */
enum {
    GSR_PRIM = 0x00, GSR_RGBAQ = 0x01, GSR_ST = 0x02, GSR_UV = 0x03, GSR_XYZF2 = 0x04, GSR_XYZ2 = 0x05,
    GSR_TEX0_1 = 0x06, GSR_CLAMP_1 = 0x08, GSR_FOG = 0x0A, GSR_XYZF3 = 0x0C, GSR_XYZ3 = 0x0D, GSR_TEX1_1 = 0x14,
    GSR_TEX2_1 = 0x16, GSR_XYOFFSET_1 = 0x18, GSR_PRMODECONT = 0x1A, GSR_PRMODE = 0x1B, GSR_TEXCLUT = 0x1C,
    GSR_SCANMSK = 0x22, GSR_MIPTBP1_1 = 0x34, GSR_MIPTBP2_1 = 0x36, GSR_TEXA = 0x3B, GSR_FOGCOL = 0x3D,
    GSR_TEXFLUSH = 0x3F, GSR_SCISSOR_1 = 0x40, GSR_ALPHA_1 = 0x42, GSR_DIMX = 0x44, GSR_DTHE = 0x45,
    GSR_COLCLAMP = 0x46, GSR_TEST_1 = 0x47, GSR_PABE = 0x49, GSR_FBA_1 = 0x4A, GSR_FRAME_1 = 0x4C, GSR_ZBUF_1 = 0x4E,
    GSR_BITBLTBUF = 0x50, GSR_TRXPOS = 0x51, GSR_TRXREG = 0x52, GSR_TRXDIR = 0x53, GSR_HWREG = 0x54,
    GSR_SIGNAL = 0x60, GSR_FINISH = 0x61, GSR_LABEL = 0x62
};

/* a vertex as the drawing stage sees it */
typedef struct {
    int32_t x, y;                      /* window position, 12.4 fixed point, XYOFFSET already subtracted */
    uint32_t z;
    uint8_t r, g, b, a;
    float s, t, q;
    uint16_t u, v;                     /* 10.4 */
    uint8_t f;                         /* fog coefficient */
} ScarGsVertex;

/* the drawing state of one primitive, decoded */
typedef struct {
    /* PRIM / PRMODE */
    uint8_t prim, iip, tme, fge, abe, aa1, fst, ctxt, fix;
    /* FRAME, ZBUF (base pointers in 64-word blocks, widths in 64 pixels) */
    uint32_t fbp, fbw, fpsm, fbmsk, zbp, zpsm, zmsk;
    int scx0, scy0, scx1, scy1;        /* scissor, inclusive */
    /* TEST */
    uint8_t ate, atst, aref, afail, date, datm, zte, ztst;
    /* ALPHA and what follows blending */
    uint8_t ba, bb, bc, bd, bfix, pabe, fba, colclamp, dthe, scanmsk;
    int8_t dimx[4][4];
    uint8_t fogr, fogg, fogb;
    /* TEX0 / TEX1 / CLAMP / TEXA / MIPTBP; level 0 .. 6 */
    uint32_t tbp[7], tbw[7], tpsm, tw, th;
    uint8_t tcc, tfx, cpsm, csm, csa, ta0, ta1, aem;
    uint8_t lcm, mxl, mmag, mmin, tl;
    int k;                             /* signed 7.4 */
    uint8_t wms, wmt;
    uint16_t minu, maxu, minv, maxv;
} ScarGsState;

typedef struct ScarGs ScarGs;

/* Where drawing goes. mem_read / mem_write tell a GPU back-end that the CPU side is about to read (or has written) a
   rectangle of local memory: transfers, CLUT loads and the read-out. They may be NULL. */
typedef struct {
    void *user;
    void (*draw)(void *user, ScarGs *gs, const ScarGsState *st, const ScarGsVertex *v, int nv);
    void (*mem_read)(void *user, ScarGs *gs, uint32_t bp, uint32_t bw, int psm, int x, int y, int w, int h);
    void (*mem_write)(void *user, ScarGs *gs, uint32_t bp, uint32_t bw, int psm, int x, int y, int w, int h);
} ScarGsBackend;

/* privileged registers of the read-out circuits, as the EE writes them */
typedef struct {
    uint64_t pmode, smode2, dispfb1, display1, dispfb2, display2, bgcolor;
} ScarGsDisplay;

enum { SCAR_GS_EV_SIGNAL = 1, SCAR_GS_EV_FINISH = 2 };   /* also the CSR bits */

typedef struct {
    uint64_t prims[8], pixels, uploads, upload_bytes, moves, downloads, clut_loads, signals, finishes, labels;
    /* unsupported or prohibited things met (each was logged once) */
    uint64_t bad_reg, bad_psm, bad_prim, bad_zte, aa1, signal_overrun, hwreg_idle, move_bpp, bad_clut;
} ScarGsStats;

struct ScarGs {
    uint32_t *mem;                     /* 4 MB */
    uint64_t reg[0x80];
    float q;                           /* the Q register between a PACKED ST and the next PACKED RGBAQ */
    uint16_t clut[512];                /* CLUT buffer: 32-bit colours have their upper halves 256 entries further on */
    uint32_t cbp[2];
    ScarGsVertex vq[3];
    int vqn;
    ScarGsState st;
    int st_dirty;
    /* transfer in progress */
    struct {
        int dir;                       /* 0 host -> local, 1 local -> host, 3 none */
        uint32_t bp, bw, psm, x0, y0, w, h, x, y;
        uint32_t acc; int nacc;        /* a pixel split between two pieces of data */
        uint64_t rbits; int nrbits;
    } trx;
    /* events: the bits are ORed into *csr; SIGLBLID is kept here; then event() */
    uint32_t *csr, own_csr;
    uint64_t siglblid;
    void *event_user;
    void (*event)(void *user, int what);
    ScarGsBackend be;
    ScarGsStats stats;
    int no_uploads;                    /* speed test: the pixels of host -> local transfers are counted, not stored */
};

ScarGs *scar_gs_create(void);          /* NULL: no memory */
void scar_gs_destroy(ScarGs *gs);
void scar_gs_reset(ScarGs *gs);        /* registers and queues; local memory keeps its contents */

/* ---- input (called by scar_gif) */
void scar_gs_write(ScarGs *gs, uint32_t reg, uint64_t v);          /* a general register */
void scar_gs_image(ScarGs *gs, const uint8_t *data, size_t bytes); /* HWREG data */

/* ---- drawing */
const ScarGsState *scar_gs_state(ScarGs *gs);                      /* decodes if a register changed */
void scar_gs_soft_draw(void *user, ScarGs *gs, const ScarGsState *st, const ScarGsVertex *v, int nv);

/* ---- local memory */
uint32_t scar_gs_addr(int psm, uint32_t bp, uint32_t bw, int x, int y);  /* index in units of the format's own storage
                                          (word / halfword / byte / nibble; words for 24-bit and the 8H / 4H formats) */
int scar_gs_psm_bits(int psm);                                     /* bits per pixel in a transfer; 0 = unknown */
uint32_t scar_gs_get(const ScarGs *gs, int psm, uint32_t bp, uint32_t bw, int x, int y);
void scar_gs_put(ScarGs *gs, int psm, uint32_t bp, uint32_t bw, int x, int y, uint32_t v);
uint32_t scar_gs_clut_entry(const ScarGs *gs, const ScarGsState *st, uint32_t index);     /* RGBA8 after TEXA */
uint32_t scar_gs_texel(const ScarGs *gs, const ScarGsState *st, int level, int x, int y); /* the same, wrapped x, y */

/* ---- local -> host */
size_t scar_gs_read_fifo(ScarGs *gs, uint8_t *dst, size_t bytes);  /* after TRXDIR = 1; returns bytes delivered */
size_t scar_gs_store_image(ScarGs *gs, uint64_t bitbltbuf, uint64_t trxpos, uint64_t trxreg, uint8_t *dst, size_t cap);

/* ---- read-out: RGB24, returns 1 and the size, or 0 when nothing is displayed / it does not fit */
int scar_gs_display(ScarGs *gs, const ScarGsDisplay *d, uint8_t *rgb, size_t cap, int *w, int *h);
int scar_gs_write_ppm(const char *path, const uint8_t *rgb, int w, int h);   /* 0 = ok */
int scar_gs_write_bmp(const char *path, const uint8_t *rgb, int w, int h);

void scar_gs_report(const ScarGs *gs);

#endif
