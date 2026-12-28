/* scar_gif.h - the GIF: GIF packets of the three paths -> GS registers (scar_gs). Each path keeps its own parse state, so
 * a packet may arrive in pieces cut at any quadword while the other paths go on. */
#ifndef SCAR_GIF_H
#define SCAR_GIF_H

#include "scar_gs.h"

typedef struct {
    uint32_t left;                     /* loops still to come in the current tag (0 = a tag is expected) */
    uint32_t nreg, reg, flg, eop;
    uint64_t regs;
    int in_packet;                     /* a tag without EOP has been seen */
} ScarGifPath;

typedef struct {
    ScarGs *gs;
    ScarGifPath path[4];               /* [1], [2], [3] */
    int mask_vif, mask_mode;           /* PATH3 masked by VIF1 MSKPATH3 / by GIF_MODE.M3R */
    uint8_t *q3; size_t q3_n, q3_cap;  /* PATH3 data held while masked (q3_n: all of them, in bytes) */
    struct { const uint8_t *ref; size_t at, n; } *piece;    /* gs->no_uploads: big pieces stay in the source's memory (ref), small
                                          ones are in q3, at .. */
    uint32_t pieces, piece_cap; size_t q3_used;
    uint64_t packets[4], qwords[4], tags;
    /* wrong or unsupported, logged once each */
    uint64_t p1_endless, q3_big, q3_lost, interleaved;
} ScarGif;

void scar_gif_init(ScarGif *g, ScarGs *gs);
void scar_gif_free(ScarGif *g);
void scar_gif_reset(ScarGif *g);                       /* GIF_CTRL.RST: drops unfinished packets and held data */
/* path 2 (VIF1 DIRECT / DIRECTHL) or 3 (GIF DMA, GIF FIFO): nq quadwords, any cut */
void scar_gif_feed(ScarGif *g, int path, const void *data, uint32_t nq);
/* PATH1: XGKICK at quadword qw of a VU data memory of memqw quadwords (the packet wraps around its end) */
void scar_gif_path1(ScarGif *g, const uint8_t *mem, uint32_t memqw, uint32_t qw);
/* PATH3 masking: which = 0 VIF1 MSKPATH3, 1 GIF_MODE.M3R. A packet already begun goes on; the rest waits here */
void scar_gif_mask3(ScarGif *g, int which, int on);
uint32_t scar_gif_stat(const ScarGif *g);              /* GIF_STAT as this model sees it (M3R, M3P, P3Q, FQC) */
void scar_gif_report(const ScarGif *g);

#endif
