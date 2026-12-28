/* scar_vu0.h - VU0 micro programs run as C (made from the user's own copy by tools/convert_vu0.py, with the PS2RC core's
 * ps2rc.vu.micro_gen). Which program set is resident is decided by the contents of the micro memory, checked again after
 * every write to it; anything not translated goes to the interpreter (scar_vu.c) and is reported. */
#ifndef SCAR_VU0_H
#define SCAR_VU0_H
#include "hle.h"

typedef struct {
    uint64_t fnv;                                  /* FNV-1a 64 of the first `bytes` bytes of micro memory */
    uint32_t bytes;
    int (*run)(R5900Ctx *c, uint32_t addr);        /* 0 ended, 1 unknown entry, 2 runaway, 3 unknown JR target */
} ScarVu0Set;
extern const ScarVu0Set scar_vu0_sets[];           /* generated; ends with run = NULL */

extern int scar_vu0_mode;                          /* 1 translated programs (default), 0 always the interpreter */
extern const char *scar_vu0_dump;                  /* folder for the micro memory images and entries seen (PC tool) */

void scar_vu0_micro_written(void);                 /* the VIF0 uploaded micro code */
int scar_vu0_run(R5900Ctx *c, uint32_t addr, uint32_t itop);      /* 1 = done, 0 = run the interpreter */
void scar_vu0_report(void);
#endif
