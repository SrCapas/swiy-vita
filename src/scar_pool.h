/* scar_pool.h - pieces of a stretch of memory, given out and taken back. The GPU and the other core may still be reading what the game has given up:
 * a piece taken back is only given out again SCAR_POOL_WAIT frames later. The memory itself is never touched here (the GPU's is slow to read) */
#ifndef SCAR_POOL_H
#define SCAR_POOL_H
#include <stddef.h>
#include <stdint.h>
#define SCAR_POOL_WAIT 5
#define SCAR_POOL_NONE ((size_t)-1)
typedef struct { uint32_t at, n; } ScarSpan;
typedef struct { uint32_t at, n, frame; } ScarLate;
typedef struct {
    uint32_t cap, left, low;           /* bytes in all, free now, and the least there ever was */
    uint32_t spans, late_in, late_out;
    ScarSpan span[4096];               /* the free stretches, by place */
    ScarLate late[4096];
} ScarPool;
void scar_pool_start(ScarPool *p, size_t cap);
size_t scar_pool_take(ScarPool *p, size_t n);              /* where it begins, a multiple of 64; SCAR_POOL_NONE: no room */
int scar_pool_give(ScarPool *p, size_t at, size_t n, uint32_t frame);     /* n as asked for; 0: could not be noted, lost until the next start */
void scar_pool_frame(ScarPool *p, uint32_t frame);         /* once a frame: what waited long enough is free */
#endif
