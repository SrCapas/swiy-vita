/* scar_tag.h - the mark every translated function leaves in a measuring build (Build-Ps2rc.ps1 -Tags): its address on a
 * side stack, taken off again at the return. Another core reads that stack (scar_probe.c); nothing is stopped and no system
 * right is needed. The normal build has none of this. */
#ifndef SCAR_TAG_H
#define SCAR_TAG_H
#include <stdint.h>

extern uint32_t *volatile scar_tag;                           /* the next free place of the running context's side stack */
void scar_tag_new(void);                                      /* first thing on a new host stack: a side stack of its own */
static inline __attribute__((always_inline)) void scar_tag_pop(uint32_t **t) { scar_tag = *t; }
#ifdef SCAR_ORDER                                             /* own PC only: counts who calls whom (scar_probe.c), for the order of the code in memory */
void scar_edge(const uint32_t *caller, uint32_t callee);
#define SCAR_TAG(a) uint32_t *scar_t_ __attribute__((cleanup(scar_tag_pop))) = scar_tag; \
    scar_edge(scar_t_, (a)); *(volatile uint32_t *)scar_t_ = (a); scar_tag = scar_t_ + 1
#else
#define SCAR_TAG(a) uint32_t *scar_t_ __attribute__((cleanup(scar_tag_pop))) = scar_tag; \
    *(volatile uint32_t *)scar_t_ = (a); scar_tag = scar_t_ + 1
#endif

#endif
