/* scar_pgo.c - only in the Vita build that records a profile (Build-Ps2rc.ps1 -Target vita -PgoRecord): once a minute writes how often each path of the
   converted code ran since the start, without stopping the game, so nothing has to be pressed and leaving with the PS button is fine. Two files in turn
   (pgo-a.bin, pgo-b.bin): one is always whole. Format as PS2RC's hle_vita_pgo.c: "PGO1", then per unit: name length, name, data length, .gcda bytes;
   tools/unpack_pgo.py reads it. Written against the interfaces of PS2RC (SandstoneDev). */
#ifdef __vita__
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/io/stat.h>
#include "hle.h"
#define DIR "ux0:data/scarfacewiy/logs/"
struct gcov_info;
extern const struct gcov_info *const __start_gcov_info[] __attribute__((weak));
extern const struct gcov_info *const __stop_gcov_info[] __attribute__((weak));
void __gcov_info_to_gcda(const struct gcov_info *, void (*)(const char *, void *), void (*)(const void *, unsigned, void *), void *(*)(unsigned, void *), void *);
static FILE *f;
static int bad;
static uint8_t unit[1 << 20];                                 /* one unit's data, to know its length before it is written */
static uint32_t n;
static void name(const char *s, void *a)
{
    (void)a;
    const uint32_t l = (uint32_t)strlen(s);
    bad |= fwrite(&l, 4, 1, f) != 1 || fwrite(s, 1, l, f) != l;
}
static void data(const void *d, unsigned l, void *a)
{
    (void)a;
    if (l > sizeof unit - n) { bad = 1; return; }
    memcpy(unit + n, d, l);
    n += l;
}
static void *none(unsigned l, void *a) { (void)l; (void)a; return NULL; }     /* value counters: not built */
static int recorder(SceSize an, void *a)
{
    (void)an; (void)a;
    const long units = __start_gcov_info ? (long)(__stop_gcov_info - __start_gcov_info) : 0;
    if (!units) { LOG("PGO: this build records nothing\n"); return 0; }
    LOG("PGO: a profile of %ld units every minute in " DIR "pgo-a.bin and pgo-b.bin\n", units);
    sceIoMkdir("ux0:data/scarfacewiy/logs", 0777);
    for (unsigned k = 0;; k++) {
        sceKernelDelayThread(60 * 1000 * 1000);
        const char *path = k & 1 ? DIR "pgo-b.bin" : DIR "pgo-a.bin";
        bad = 0;
        f = fopen(path, "wb");
        if (!f) { LOG("PGO: cannot write %s\n", path); continue; }
        bad |= fwrite("PGO1", 1, 4, f) != 4;
        for (long i = 0; i < units; i++) {
            n = 0;
            __gcov_info_to_gcda(__start_gcov_info[i], name, data, none, NULL);
            bad |= fwrite(&n, 4, 1, f) != 1 || fwrite(unit, 1, n, f) != n;
        }
        bad |= fwrite("END1", 1, 4, f) != 4;
        bad |= fclose(f) != 0;
        LOG("PGO: %s, minute %u%s\n", path, k + 1, bad ? ": NOT WRITTEN" : "");
    }
}
__attribute__((constructor)) static void start(void)
{
    const SceUID t = sceKernelCreateThread("scar_pgo", recorder, 0x10000100 + 40, 0x8000, 0, SCE_KERNEL_CPU_MASK_USER_1, NULL);
    if (t >= 0) sceKernelStartThread(t, 0, NULL);
}
#endif