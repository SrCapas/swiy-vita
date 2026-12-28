/* scar_near.h - asks the processor for a line of memory (32 bytes) that will be read soon: only a hint, no result depends on it. */
#ifndef SCAR_NEAR_H
#define SCAR_NEAR_H
/* For the CPU's model (tests only) it is a load behind a mark: the emulator does not show prefetches */
#if defined(SCAR_TEST_HASH) && defined(__arm__)
static inline __attribute__((always_inline)) void ahead(const void *p) { __asm__ volatile("nop.w\n\tldrb.w ip, [%0]" : : "r"(p) : "ip"); }
#else
static inline __attribute__((always_inline)) void ahead(const void *p) { __builtin_prefetch(p); }
#endif
#endif
