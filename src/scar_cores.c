/* scar_cores.c - the Vita keeps its fourth core for the system; a plugin the player may have installed (CapUnlocker) opens it to games. Nothing here needs it: when it is
 * open, the threads that only help go there (the lists for the GPU, the copies' helper, the reader ahead, the card's reader, the sound) and the second core of the picture has its
 * time for the picture; when it is not, they stay where they were.
 * It is asked for once, with a thread that is made for that core and thrown away without running: without the plugin the kernel refuses it.
 *
 * The clock: plugins change it under the system's back, which goes on saying 444 MHz. So it is measured, by additions that wait for one another, one cycle each.
 *
 * --core4 0: as if it were closed (to compare); 1, the default: used if it is open. Written against the interfaces of PS2RC (SandstoneDev). */
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "scar_cores.h"

static int want = 1;
int scar_cores_option(const char *name, const char *v)
{
    if (strcmp(name, "--core4")) return 0;
    want = atoi(v);
    return 1;
}
#ifdef __vita__
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
int hle_vita_snd_place(int mask);                                     /* PS2RC's: the cores its sound may use. It says which it uses now, 0 if they were chosen by an option */
static int nothing(SceSize n, void *a) { (void)n; (void)a; return 0; }
int scar_core4(void)
{
    static int open = -1;
    if (open < 0) {
        const SceUID t = want ? sceKernelCreateThread("scar_core4", nothing, 0x10000100, 0x1000, 0, SCE_KERNEL_CPU_MASK_SYSTEM, NULL) : -1;
        open = t >= 0;
        if (open) sceKernelDeleteThread(t);
        if (!want) LOG("CORES: the fourth core is not asked for (--core4 0): three are used\n");
        else if (open) {                                              /* the sound took a sixth of a core from the game and the picture, above the picture's hands */
            const int at = hle_vita_snd_place(SCE_KERNEL_CPU_MASK_SYSTEM);
            LOG("CORES: the fourth core is open (a plugin): the lists, the helper, the readers%s go there\n", at == SCE_KERNEL_CPU_MASK_SYSTEM ? " and the sound" : "");
        }
        else LOG("CORES: the fourth core is closed (%08x): three are used\n", (unsigned)t);
    }
    return open;
}
int scar_core4_or(int mask) { return scar_core4() ? SCE_KERNEL_CPU_MASK_SYSTEM : mask; }
int scar_cpu_mhz(void)
{
    enum { ROUNDS = 512, EACH = 64 };
    uint32_t least = ~0u;
    for (int k = 0; k < 3; k++) {                                     /* the shortest: the others were interrupted */
        uint32_t n = ROUNDS, x = 1;
        const SceInt64 t = sceKernelGetProcessTimeWide();
        __asm__ volatile("1:\n.rept 64\nadd %1, %1, %1\n.endr\nsubs %0, %0, #1\nbne 1b\n" : "+r"(n), "+r"(x) : : "cc");
        const uint32_t d = (uint32_t)(sceKernelGetProcessTimeWide() - t);
        if (d < least) least = d;
    }
    return least ? (int)((ROUNDS * (EACH + 1) + least / 2) / least) : 0;
}
#else
int scar_core4(void) { return 0; }
int scar_core4_or(int mask) { return mask; }
int scar_cpu_mhz(void) { return 0; }
#endif
