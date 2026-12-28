/* scar_engine.h - what SLUS_211.11's engine needs from the runtime besides fibers (scar_fiber.h):
 * the VU0 view of VU1's registers, the code overlays, the interrupt-side alarm system calls and the frame pacing.
 *
 * Written against the interfaces of PS2RC (SandstoneDev, PS2RC licence; the Vita tree by Handsome-B). */
#ifndef SCAR_ENGINE_H
#define SCAR_ENGINE_H

#include <stdint.h>

/* ---- VU1's registers as VU0 data memory (0x4000-0x43ff, one register per quadword)
   Generated code (tools/ps2rc_translate.py) sends the VU0 load / store instructions whose quadword address has bit
   0x400 here, at quadword address & 0x3f. A VU1 model keeps these registers here, or copies them in before and out
   after each micro program. The game writes VI20 (R, the seed of the random numbers) this way, in 00633770. */
#define SCAR_VU1_WINDOW_BYTES 0x400
extern uint8_t scar_vu1_window[];              /* 16-byte aligned, SCAR_VU1_WINDOW_BYTES */
typedef struct __attribute__((may_alias, aligned(16))) {
    uint32_t vf[32][4];                        /* x y z w, IEEE bits */
    uint32_t vi[32][4];                        /* word 0 holds the value: 0-15 VI (16 bits), then SCAR_VI_* */
} ScarVu1Regs;
#define SCAR_VU1_REGS ((ScarVu1Regs *)(void *)scar_vu1_window)
enum { SCAR_VI_STATUS = 16, SCAR_VI_MAC = 17, SCAR_VI_CLIP = 18, SCAR_VI_R = 20, SCAR_VI_I = 21, SCAR_VI_Q = 22,
       SCAR_VI_P = 23, SCAR_VI_TPC = 26 };

/* ---- frame pacing: vertical blanks that a finished frame costs at least (default 1; 2 = at most 30 frames/s;
   0 = off). Applied by the hook scar_swap_buffers (00645ea0, the display's SwapBuffers). */
extern unsigned scar_frame_min_fields;
extern int scar_subtitles;                    /* --subtitles 1: the game's own switch, off on the American disc */
extern int scar_wide;                         /* --native-wide 1: the game's own widescreen: it also prepares what lies at the sides of a 16:9 picture */

void scar_engine_init(void);                   /* from hle_pack_boot_init */
void scar_engine_report(void);                 /* from hle_pack_report */

void scar_engine_between(R5900Ctx *c);      /* the game's side of a frame's end when the picture is made beside it (scar_beside.c) */
#endif