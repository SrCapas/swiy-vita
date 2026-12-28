/* scar_vu0.c - see scar_vu0.h. */
#include <stdio.h>
#include <string.h>
#include "scar_vu0.h"

int scar_vu0_mode = 1;
const char *scar_vu0_dump;
extern volatile uint32_t hle_vu0_micro_touch;               /* hle_mmio.c: an EE access or DMA reached the micro memory */

static int dirty = 1;
static uint32_t touch;
static const ScarVu0Set *cur;
static uint64_t n_run, n_interp, n_checks, n_bad;

#ifdef SCAR_BESIDE
#define MICRO (rt_vu0_mem_of[0] - 0x4000)      /* one micro memory for both sides; the picture's has only its own data memory (src/scar_beside.c) */
#else
#define MICRO (rt_vu0_mem - 0x4000)
#endif
void scar_vu0_micro_written(void) { dirty = 1; }

static uint64_t fnv(const uint8_t *p, uint32_t n)
{
    uint64_t h = 0xCBF29CE484222325ull;
    while (n--) h = (h ^ *p++) * 0x100000001B3ull;
    return h;
}

/* one file per distinct micro memory, one line per entry used with it */
static void dump(uint32_t addr)
{
    static uint64_t sets[16];
    static uint8_t seen[16][512];
    static int n, at = -1;
    char path[512];
    if (dirty || at < 0) {
        uint64_t h = fnv(MICRO, 0x1000);
        for (at = 0; at < n && sets[at] != h; at++) ;
        if (at == n) {
            if (n == 16) { at = -1; LOG("vu0: more than 16 micro memory images\n"); return; }
            sets[n++] = h;
            snprintf(path, sizeof path, "%s/vu0_%016llx.bin", scar_vu0_dump, (unsigned long long)h);
            FILE *f = fopen(path, "wb");
            if (!f) { LOG("vu0: cannot write %s\n", path); scar_vu0_dump = NULL; return; }
            fwrite(MICRO, 1, 0x1000, f);
            fclose(f);
        }
    }
    if (seen[at][addr / 8 & 511]) return;
    seen[at][addr / 8 & 511] = 1;
    snprintf(path, sizeof path, "%s/vu0_%016llx.txt", scar_vu0_dump, (unsigned long long)sets[at]);
    FILE *f = fopen(path, "a");
    if (f) { fprintf(f, "0x%x\n", (unsigned)addr); fclose(f); }
}

int scar_vu0_run(R5900Ctx *c, uint32_t addr, uint32_t itop)
{
    if (touch != hle_vu0_micro_touch) { touch = hle_vu0_micro_touch; dirty = 1; }
    if (__builtin_expect(scar_vu0_dump != NULL, 0)) dump(addr);
    if (__builtin_expect(dirty, 0)) {
        dirty = 0;
        n_checks++;
        for (cur = scar_vu0_sets; cur->run; cur++)
            if (fnv(MICRO, cur->bytes) == cur->fnv) break;
    }
    if (scar_vu0_mode && cur->run) {
        rt_vu0_itop = itop;
        int r = cur->run(c, addr);
        if (r == 0) { n_run++; return 1; }
        if (r != 1) { if (!n_bad++) LOG("vu0: program %x ended with code %d\n", (unsigned)addr, r); return 1; }
    }
    if (!n_interp++ && scar_vu0_mode) LOG("vu0: program %x is not translated: interpreter (slow)\n", (unsigned)addr);
    return 0;
}

void scar_vu0_report(void)
{
    LOG("scar vu0: %llu programs as C, %llu interpreted, %llu micro memory checks, %llu ended badly\n",
        (unsigned long long)n_run, (unsigned long long)n_interp, (unsigned long long)n_checks, (unsigned long long)n_bad);
}
