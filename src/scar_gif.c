/* scar_gif.c - see scar_gif.h */
#include <stdlib.h>
#include <string.h>
#include "scar_gif.h"

void scar_gif_init(ScarGif *g, ScarGs *gs)
{
    memset(g, 0, sizeof *g);
    g->gs = gs;
}

void scar_gif_free(ScarGif *g)
{
    free(g->q3);
    g->q3 = NULL;
    g->q3_n = g->q3_cap = g->q3_used = 0;
    free(g->piece);
    g->piece = NULL;
    g->pieces = g->piece_cap = 0;
}

void scar_gif_reset(ScarGif *g)
{
    memset(g->path, 0, sizeof g->path);
    g->mask_vif = g->mask_mode = 0;
    g->q3_n = g->q3_used = 0;
    g->pieces = 0;
}

static inline uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

static void packed(ScarGs *gs, uint32_t desc, uint64_t lo, uint64_t hi)
{
    switch (desc) {
    case 0x0: scar_gs_write(gs, GSR_PRIM, lo & 0x7FF); return;
    case 0x1: {                                        /* RGBAQ: 8 bits of each word; Q from the last PACKED ST */
        uint32_t q;
        memcpy(&q, &gs->q, 4);
        scar_gs_write(gs, GSR_RGBAQ, (lo & 0xFF) | (lo >> 32 & 0xFF) << 8 | (hi & 0xFF) << 16 | (hi >> 32 & 0xFF) << 24 |
                                         (uint64_t)q << 32);
        return;
    }
    case 0x2: {
        uint32_t q = (uint32_t)hi;
        memcpy(&gs->q, &q, 4);
        scar_gs_write(gs, GSR_ST, lo);
        return;
    }
    case 0x3: scar_gs_write(gs, GSR_UV, (lo & 0x3FFF) | (lo >> 32 & 0x3FFF) << 16); return;
    case 0x4:                                          /* XYZF2, or XYZF3 with ADC */
        scar_gs_write(gs, hi >> 47 & 1 ? GSR_XYZF3 : GSR_XYZF2,
                      (lo & 0xFFFF) | (lo >> 32 & 0xFFFF) << 16 | (hi >> 4 & 0xFFFFFF) << 32 | (hi >> 36 & 0xFF) << 56);
        return;
    case 0x5:
        scar_gs_write(gs, hi >> 47 & 1 ? GSR_XYZ3 : GSR_XYZ2, (lo & 0xFFFF) | (lo >> 32 & 0xFFFF) << 16 | hi << 32);
        return;
    case 0xA: scar_gs_write(gs, GSR_FOG, (hi >> 36 & 0xFF) << 56); return;
    case 0xE: scar_gs_write(gs, (uint32_t)hi & 0x7F, lo); return;      /* A+D */
    case 0xF: return;                                  /* NOP */
    default: scar_gs_write(gs, desc, lo);              /* TEX0_x, CLAMP_x, XYZF3, XYZ3: the low 64 bits as they are */
    }
}

/* returns the quadwords consumed; stops after a tag chain's EOP packet when stop_eop is set (PATH1), or at a packet
   boundary when *gate says so (PATH3 masked) */
static uint32_t walk(ScarGif *g, int path, const uint8_t *d, uint32_t nq, int stop_eop, int gated)
{
    ScarGifPath *p = &g->path[path];
    ScarGs *gs = g->gs;
    uint32_t i = 0;
    while (i < nq) {
        if (!p->left) {                                /* a GIFtag */
            if (gated && !p->in_packet && (g->mask_vif || g->mask_mode)) break;
            uint64_t lo = rd64(d + 16 * i), hi = rd64(d + 16 * i + 8);
            i++;
            g->tags++;
            p->eop = lo >> 15 & 1;
            p->left = lo & 0x7FFF;
            p->flg = lo >> 58 & 3;
            p->nreg = lo >> 60 ? (uint32_t)(lo >> 60) : 16;
            p->regs = hi;
            p->reg = 0;
            p->in_packet = 1;
            if (p->left) {
                gs->q = 1.0f;
                if (p->flg == 0 && (lo >> 46 & 1)) scar_gs_write(gs, GSR_PRIM, lo >> 47 & 0x7FF);
            }
        } else if (p->flg >= 2) {                      /* IMAGE */
            uint32_t n = nq - i;
            if (n > p->left) n = p->left;
            scar_gs_image(gs, d + 16 * (size_t)i, 16 * (size_t)n);
            i += n;
            p->left -= n;
        } else if (p->flg == 0) {                      /* PACKED */
            packed(gs, p->regs >> (4 * p->reg) & 15, rd64(d + 16 * i), rd64(d + 16 * i + 8));
            i++;
            if (++p->reg == p->nreg) { p->reg = 0; p->left--; }
        } else {                                       /* REGLIST: two registers a quadword; an odd one out is padding */
            for (int h = 0; h < 2 && p->left; h++) {
                uint32_t r = p->regs >> (4 * p->reg) & 15;
                if (r < 14) scar_gs_write(gs, r, rd64(d + 16 * i + 8 * h));      /* A+D and NOP do nothing here */
                if (++p->reg == p->nreg) { p->reg = 0; p->left--; }
            }
            i++;
        }
        if (!p->left && p->eop) {
            p->eop = 0;
            p->in_packet = 0;
            g->packets[path]++;
            if (stop_eop) break;
        }
    }
    g->qwords[path] += i;
    return i;
}

static void hold3(ScarGif *g, const uint8_t *d, size_t n)
{
    if (g->gs->no_uploads) {                           /* nobody will read the pixels: do not copy them */
        if (g->pieces == g->piece_cap) {
            uint32_t cap = g->piece_cap ? g->piece_cap * 2 : 256;
            void *q = realloc(g->piece, cap * sizeof *g->piece);
            if (!q) {
                SCAR_LOUD(g->q3_lost, "GIF: no memory for %u pieces of masked PATH3 data - LOST\n", (unsigned)cap);
                return;
            }
            g->piece = q;
            g->piece_cap = cap;
        }
        g->piece[g->pieces].ref = n >= 1024 ? d : NULL;
        g->piece[g->pieces].at = g->q3_used;
        g->piece[g->pieces++].n = n;
        if (n >= 1024) { g->q3_n += n; return; }
    }
    if (g->q3_used + n > g->q3_cap) {
        size_t cap = g->q3_cap ? g->q3_cap * 2 : 65536;
        while (cap < g->q3_used + n) cap *= 2;
        uint8_t *q = realloc(g->q3, cap);
        if (!q) {
            SCAR_LOUD(g->q3_lost, "GIF: no memory for %u bytes of masked PATH3 data - LOST\n", (unsigned)cap);
            return;
        }
        g->q3 = q;
        g->q3_cap = cap;
    }
    memcpy(g->q3 + g->q3_used, d, n);
    g->q3_used += n;
    g->q3_n += n;
    if (g->q3_n > 16u << 20) SCAR_LOUD(g->q3_big, "GIF: over 16 MB of PATH3 data waiting - is PATH3 ever unmasked?\n");
}

void scar_gif_feed(ScarGif *g, int path, const void *data, uint32_t nq)
{
    const uint8_t *d = data;
    if (path != 3) {
        if (g->path[3].in_packet && !g->path[2].in_packet) g->interleaved++;     /* the console would wait for PATH3's EOP */
        walk(g, path, d, nq, 0, 0);
        return;
    }
    uint32_t n = g->q3_n ? 0 : walk(g, 3, d, nq, 0, 1);
    if (n < nq) hold3(g, d + 16 * (size_t)n, 16 * (size_t)(nq - n));
}

void scar_gif_mask3(ScarGif *g, int which, int on)
{
    if (which) g->mask_mode = on != 0; else g->mask_vif = on != 0;
    if (g->mask_vif || g->mask_mode || !g->q3_n) return;
    /* nothing in walk() can mask PATH3 again, so everything held goes out */
    if (g->pieces) for (uint32_t k = 0; k < g->pieces; k++)
        walk(g, 3, g->piece[k].ref ? g->piece[k].ref : g->q3 + g->piece[k].at, (uint32_t)(g->piece[k].n / 16), 0, 1);
    else walk(g, 3, g->q3, (uint32_t)(g->q3_n / 16), 0, 1);
    g->q3_n = g->q3_used = 0;
    g->pieces = 0;
}

void scar_gif_path1(ScarGif *g, const uint8_t *mem, uint32_t memqw, uint32_t qw)
{
    uint32_t left = memqw;                             /* a packet cannot be longer than the memory it lies in */
    memset(&g->path[1], 0, sizeof g->path[1]);
    qw %= memqw;
    while (left) {
        uint32_t n = memqw - qw;
        if (n > left) n = left;
        left -= walk(g, 1, mem + 16 * (size_t)qw, n, 1, 0);
        if (!g->path[1].in_packet) return;
        qw = 0;
    }
    SCAR_LOUD(g->p1_endless, "GIF: XGKICK packet with no EOP in the whole VU memory - cut there\n");
    memset(&g->path[1], 0, sizeof g->path[1]);
}

uint32_t scar_gif_stat(const ScarGif *g)
{
    uint32_t fqc = g->q3_n / 16 > 16 ? 16 : (uint32_t)(g->q3_n / 16);
    return (g->mask_mode ? 1u : 0) | (g->mask_vif ? 2u : 0) | (g->q3_n ? 0x40u : 0) | fqc << 24;
}

void scar_gif_report(const ScarGif *g)
{
#define U(x) (unsigned long long)(x)
    scar_gfx_logf("GIF: PATH1 %llu packets %llu qw, PATH2 %llu / %llu, PATH3 %llu / %llu, %llu tags, PATH2 packets begun "
                  "inside a PATH3 packet %llu\n", U(g->packets[1]), U(g->qwords[1]), U(g->packets[2]), U(g->qwords[2]),
                  U(g->packets[3]), U(g->qwords[3]), U(g->tags), U(g->interleaved));
    if (g->p1_endless | g->q3_big | g->q3_lost)
        scar_gfx_logf("GIF PROBLEMS: PATH1 packets without EOP %llu, PATH3 queue too long %llu, PATH3 data lost %llu\n",
                      U(g->p1_endless), U(g->q3_big), U(g->q3_lost));
#undef U
}
