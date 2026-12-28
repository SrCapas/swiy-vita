/* scar_iop.h - Scarface's IOP side on the PS2RC runtime: module loading from IOP memory, disc reads into IOP memory, the
 * IOP heap as the game sees it, and the IOP imports the core's runtime lacks. See scar_iop.c. */
#ifndef SCAR_IOP_H
#define SCAR_IOP_H

#include <stdint.h>
#include "hle_iop_rt.h"

void scar_iop_init(void);     /* from hle_pack_iop_init: binds the imports, reserves the translated modules' addresses */
void scar_iop_report(void);   /* from hle_pack_iop_report: modules, reads, heap, every unsupported call with its count */

/* what an IRX image is */
enum {
    SCAR_IRX_BAD = 0,         /* not an IRX */
    SCAR_IRX_TRANSLATED,      /* one of hle_iop_modules (entry), byte for byte the file it was translated from */
    SCAR_IRX_HLE,             /* a Sony library module whose services the core provides */
    SCAR_IRX_MISMATCH,        /* named like a translated module, but another build of it */
    SCAR_IRX_UNKNOWN          /* nobody can run it */
};
typedef struct {
    char name[32];            /* .iopmod name */
    char md5[33];             /* of the file */
    uint32_t version, entry, gp, text, data, bss;    /* .iopmod fields (addresses before relocation) */
    uint32_t file_size;       /* end of the last section / header in the image */
    uint32_t mem_size;        /* bytes the loaded module takes */
    const HleIopModuleEntry *mod;    /* SCAR_IRX_TRANSLATED / _MISMATCH */
} ScarIrx;
int scar_iop_identify(const uint8_t *image, uint32_t avail, ScarIrx *x);

/* the IOP heap: free bytes from the runtime's own block list */
typedef struct { uint32_t total, free, max_free; int blocks; } ScarIopMem;
void scar_iop_mem(IopRt *rt, ScarIopMem *m);
/* sysmem QueryBlockTopAddress / QueryBlockSize: the block (used, or free: bit 31 set in *top) holding addr; 0 = found */
int scar_iop_block(IopRt *rt, uint32_t addr, uint32_t *top, uint32_t *size);

uint32_t scar_iop_unsupported_total(void);           /* unsupported calls so far (0 = nothing was refused) */

#endif
