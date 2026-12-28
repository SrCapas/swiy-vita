/* scar_vif.h - VIF0 / VIF1: VIF codes -> VU memory, micro memory, program starts, PATH2 data.
 *
 * Connecting it to the PS2RC core (tests/gfx/pack_glue_example.c is a complete, compiled example):
 *   hle_pack_gfx(ch, tag, data, n)      ch 0 / 1: scar_vif_dma(vif, tag + 8, 2) or scar_vif_dma(vif, data, 4 * n)
 *                                       ch 2:     scar_gif_feed(gif, 3, data, n)
 *   hle_pack_gfx_held(ch)               ch 0 / 1: vif->stalled            (core-edits/graphics.json)
 *   hle_pack_gfx_reg(write, off, &v)    scar_vif_reg_read / _write, scar_gif_stat, GIF_CTRL / GIF_MODE   (same)
 *   ScarVif.mscal  -> scar_vu_run ;  ScarVu.xgkick -> scar_gif_path1 ;  ScarVif.direct -> scar_gif_feed(gif, 2, ..)
 *   ScarVif.irq    -> hle_intc_raise(4 or 5)
 */
#ifndef SCAR_VIF_H
#define SCAR_VIF_H

#include <stddef.h>
#include <stdint.h>

/* VIFn_STAT */
#define VIF_STAT_VPS   0x3u            /* 0 idle, 1 waiting for the data of a code */
#define VIF_STAT_MRK   0x40u
#define VIF_STAT_DBF   0x80u
#define VIF_STAT_VSS   0x100u          /* stopped by FBRST.STP */
#define VIF_STAT_VFS   0x200u          /* stopped by FBRST.FBK */
#define VIF_STAT_VIS   0x400u          /* stopped by a code's interrupt bit */
#define VIF_STAT_INT   0x800u
#define VIF_STAT_ER1   0x2000u         /* an undefined code */
/* VIFn_ERR */
#define VIF_ERR_MII 1u                 /* ignore interrupt bits */
#define VIF_ERR_ME0 2u
#define VIF_ERR_ME1 4u                 /* ignore undefined codes */

typedef struct ScarVif {
    int unit;                          /* 0 / 1 */
    uint8_t *micro, *mem;              /* the VU's memories */
    uint32_t micro_size, mem_size;     /* bytes, powers of two */
    void *user;
    void (*mscal)(void *user, struct ScarVif *v, int addr);     /* run the VU to its end: addr = instruction index, or -1
                                          to go on from TPC (MSCNT). top / itop are already set */
    void (*direct)(void *user, const uint8_t *data, uint32_t nq);        /* PATH2 */
    void (*mask3)(void *user, int on);                          /* MSKPATH3 */
    void (*irq)(void *user, struct ScarVif *v);                 /* INTC 4 + unit */
    void (*micro_written)(void *user, uint32_t addr, uint32_t bytes);    /* after an MPG (may be NULL) */
    /* registers */
    uint32_t stat, err, mark, cl, wl, mode, num, mask, code, itops, itop, base, ofst, tops, top, row[4], col[4];
    int discard;                       /* no VU1 program will run: UNPACK and MPG data are passed over, neither stored nor copied */
    int stalled;                       /* no more codes are taken until FBRST.STC */
    int irq_pending;                   /* the current code has the interrupt bit */
    /* the code in progress */
    uint32_t need, have;               /* its data, in words */
    int busy;
    uint32_t buf[1024 + 4];
    /* scar_vif_dma's data waiting for the end of a stall */
    uint32_t *pend; size_t pend_n, pend_off, pend_cap;
    const uint8_t *pend_ref;           /* discard: they are still in the source's memory, here, and not in pend */
    uint64_t codes[128], stalls, unpack_qw, held_words;
    uint64_t bad_code, bad_unpack, bad_wl, fill_nodata, lost, busy_reset;  /* logged once each */
} ScarVif;

void scar_vif_init(ScarVif *v, int unit, uint8_t *micro, uint32_t micro_size, uint8_t *mem, uint32_t mem_size);
void scar_vif_free(ScarVif *v);
/* Takes words of the stream until they end or the VIF stalls; returns how many it consumed (v->stalled tells why fewer).
   The caller feeds the rest after the stall. */
uint32_t scar_vif_feed(ScarVif *v, const void *data, uint32_t nwords);
/* The same for a DMA source that cannot wait: what a stall leaves is kept and goes on first when the stall ends.
   Returns 1 when everything was taken, 0 when the VIF is stalled. */
int scar_vif_dma(ScarVif *v, const void *data, uint32_t nwords);
/* offsets 0x00 .. 0x170 of the VIF's register block (0x10003800 / 0x10003C00) */
uint32_t scar_vif_reg_read(const ScarVif *v, uint32_t off);
void scar_vif_reg_write(ScarVif *v, uint32_t off, uint32_t val);   /* FBRST.STC resumes, and runs what scar_vif_dma kept */
void scar_vif_report(const ScarVif *v);

#endif
