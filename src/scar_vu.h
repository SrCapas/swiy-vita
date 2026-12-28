/* scar_vu.h - interpreter of VU micro mode: VU1 (16 KB + 16 KB) and VU0's micro programs (4 KB + 4 KB).
 *
 * Runs a program to its end with the pipelines' visible effects: FMAC results interlocked per lane, MAC / status / clip
 * flags 4 cycles after their instruction, Q and P after their unit's latency, delay slots, branches seeing the VI value
 * from before an integer operation in the instruction just ahead.
 *
 * Arithmetic follows the PS2RC runtime's VU0 model (r5900_rt.h, itself after PCSX2): operands with exponent 0 are +-0, with
 * exponent 255 +-0x7F7FFFFF; results are truncated; overflow gives +-0x7F7FFFFF, underflow +-0. */
#ifndef SCAR_VU_H
#define SCAR_VU_H

#include <stdint.h>

/* Same layout as the core's R5900VU0, so VU0 runs on the caller's registers: vu.r = (ScarVuRegs *)&c->vu0 */
typedef struct {
    uint32_t vf[32][4] __attribute__((aligned(16)));
    uint32_t acc[4];
    uint32_t vi[32];                   /* 0-15 VI, then the control registers below */
} ScarVuRegs;
enum { VUR_STATUS = 16, VUR_MAC = 17, VUR_CLIP = 18, VUR_R = 20, VUR_I = 21, VUR_Q = 22, VUR_P = 23, VUR_TPC = 26 };

enum { SCAR_VU_END = 0, SCAR_VU_DBIT = 1, SCAR_VU_TBIT = 2, SCAR_VU_RUNAWAY = 3 };

typedef struct {                       /* one instruction pair, decoded */
    uint32_t lower, upper;
    uint8_t valid, uop, usrc, udest, us, ut, ud, uacc, ubc, ushift;
    uint8_t lop, ldest, ls, lt, ld, lfs, lft, lkind;
    uint16_t vird;                     /* VI registers read */
    int32_t imm;
    uint8_t rr[4], rm[4], nr;          /* VF registers read and their lanes */
} ScarVuDec;

typedef struct ScarVu {
    int unit;
    uint8_t *micro, *mem;
    uint32_t micro_size, mem_size;     /* bytes, powers of two */
    ScarVuRegs *r, own;                /* r = &own unless the caller points it elsewhere */
    struct ScarVu *vu1;                /* VU0: the VU1 whose registers its data addresses 0x4000-0x43ff reach */
    uint32_t top, itop;                /* XTOP, XITOP */
    int de, te;                        /* FBRST.DEn / TEn: the D / T bits stop the program */
    void *user;
    void (*xgkick)(void *user, struct ScarVu *vu, uint32_t qw);       /* VU1: the packet at quadword qw */
    uint64_t limit;                    /* instruction pairs in one run before it counts as a runaway */
    uint64_t runs, steps, max_steps, kicks, stall_cycles;
    uint64_t runaway, bad_op, bad_kick, bad_window;                   /* logged once each */
    /* pipelines */
    uint64_t cyc, vf_ready[32][4], vi_ready[16], q_ready, p_ready;
    uint64_t vi_cyc[16];               /* last integer operation on a VI, and what it held before */
    uint16_t vi_old[16];
    int q_busy, p_busy;
    uint32_t q_next, q_flags, p_next;
    struct { uint64_t at; uint8_t kind; uint32_t v; } fl[16];         /* flag results on their way, oldest first */
    unsigned fl_h, fl_t;
    uint32_t run_mac, run_clip;
    ScarVuDec dec[2048];
} ScarVu;

void scar_vu_init(ScarVu *vu, int unit, uint8_t *micro, uint32_t micro_size, uint8_t *mem, uint32_t mem_size);
/* pc: instruction index (MSCAL's operand; a VCALLMS byte address / 8), or -1 = go on from TPC. Returns SCAR_VU_*; TPC, the
   flags, Q and P are final in vu->r afterwards. */
int scar_vu_run(ScarVu *vu, int pc);
/* the 0x400-byte window on a VU's registers at VU0 data 0x4000: VF n at 16 n, VI / control n at 0x200 + 16 n */
uint32_t scar_vu_window_read(const ScarVu *vu, uint32_t off);
void scar_vu_window_write(ScarVu *vu, uint32_t off, uint32_t val);
void scar_vu_report(const ScarVu *vu);

#endif
