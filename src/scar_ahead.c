/* scar_ahead.c - the code of the next moments brought near before it is needed (build.py --beside)
 *
 * In a frame the game's thread runs some 700 KB of code, nearly all of it once, in nearly the same order each time; the picture's first hand 290 KB. The cache that the
 * cores share (2 MB) does not hold it from one frame to the next: the memory of the copies and of the lists goes through it in between. So each line of code
 * is waited for, one by one: a sixth of the game's time in the model of the CPU. The core that gives the lists to the GPU is idle in part of the frame: a thread there reads
 * the lines a little before the game comes to them. It changes nothing that the game sees: it only reads code.
 *
 * Which lines and in what order: scar_ahead_table, empty here. tools/make_ahead.py fills it in the linked program: it takes the lines of C that ran in every frame of the
 * model (ahead_lines.txt, not in the repository, as order.ld) and looks where the compiler put them.
 * How far the game is: the functions below, each at its place in the frame. A place that comes again, or late, does no harm.
 *
 * --ahead 0: off. */
#include "scar_beside.h"
#ifdef SCAR_BESIDE
#include "hle.h"
#include "scar_ahead.h"
#include "scar_cores.h"
#include <stdlib.h>
#include <string.h>

static int on = 1;
int scar_ahead_option(const char *name, const char *v)
{
    if (strcmp(name, "--ahead")) return 0;
    on = atoi(v);
    return 1;
}

enum { MOST_PLACES = 40, MOST_PIECES = 8192 };         /* as in tools/make_ahead.py */
typedef struct {
    uint32_t magic, places;                             /* places 0: not filled */
    uint16_t starts[2][MOST_PLACES];                    /* the pieces that come before each place */
    int32_t pieces[2][MOST_PIECES];                     /* lines of 32 bytes: from scar_ahead() to the first << 8 | how many */
} Table;
__attribute__((used, section(".data.scar_ahead"))) Table scar_ahead_table = {0x41484431, 0, {{0}}, {{0}}};
static const Table *table(void) { const Table *t = &scar_ahead_table; __asm__("" : "+r"(t)); return t; }        /* the compiler must not take it for empty */
#if defined(SCAR_TEST_HASH) && defined(__arm__)
static inline __attribute__((always_inline)) void near_soon(const uint8_t *p) { __asm__ volatile("nop.w\n\tldrb.w ip, [%0]" : : "r"(p) : "ip"); }       /* as in scar_beside.c: the model */
#else
static inline __attribute__((always_inline)) void near_soon(const uint8_t *p) { __builtin_prefetch(p + 128); (void)*(const volatile uint8_t *)p; }
#endif
static int place[2], brought[2];       /* how far each runs; what is here already */
static uint64_t lines, wakes;
static void bring(int who)
{
    const Table *const t = table();
    const int places = (int)t->places;
    const uintptr_t base = (uintptr_t)scar_ahead & ~(uintptr_t)31;
    const int to = __atomic_load_n(&place[who], __ATOMIC_ACQUIRE) + 2;        /* what it is in now, and the next */
    if (to < brought[who]) brought[who] = 0;                  /* a new frame */
    if (brought[who] < to - 2) brought[who] = to - 2;         /* late: what is behind is of no use */
    while (brought[who] < to && brought[who] <= places) {
        const int32_t *p = t->pieces[who] + t->starts[who][brought[who]], *const end = t->pieces[who] + t->starts[who][brought[who] + 1];
        for (; p < end; p++) {
            const uint8_t *a = (const uint8_t *)(base + (uintptr_t)(intptr_t)(*p >> 8) * 32), *const z = a + (*p & 255) * 32;
            for (; a < z; a += 32) near_soon(a), lines++;
        }
        brought[who]++;
        if (__atomic_load_n(&place[who], __ATOMIC_ACQUIRE) + 2 != to) return;  /* it went on: from there */
    }
}
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
typedef SceUID Sem;
static Sem go = -1;
static void down(void) { while (sceKernelWaitSema(go, 1, NULL) < 0) sceKernelDelayThread(1000); }
static void up(void) { sceKernelSignalSema(go, 1); }
static int ahead_main(SceSize n, void *a);
void scar_beside_worker(int k, int id);                            /* scar_beside.c: whose times the log tells */
static int thread_up(void)
{
    go = sceKernelCreateSema("scar_ahead", 0, 0, 1000, NULL);
    if (go < 0) return 0;
    /* on the core of the picture's second hand, under it (0x10000114): it has that core while the second hand waits for the first. Above it, on the Vita, what it did
       for the game and the first hand went onto the time of the whole picture. The fourth core, where it is open, has room for it at any time */
    const SceUID t = sceKernelCreateThread("scar_ahead", ahead_main, 0x10000118, 0x4000, 0, scar_core4_or(SCE_KERNEL_CPU_MASK_USER_2), NULL);
    if (t >= 0) scar_beside_worker(5, t);
    return t >= 0 && sceKernelStartThread(t, 0, NULL) >= 0;
}
#else
#include <pthread.h>
#include <semaphore.h>
static sem_t go;
static void down(void) { while (sem_wait(&go)) {} }
static void up(void) { sem_post(&go); }
static void *ahead_main(void *a);
static int thread_up(void) { pthread_t t; return !sem_init(&go, 0, 0) && !pthread_create(&t, NULL, ahead_main, NULL); }
#endif
static void runs(void) { for (;;) { down(); wakes++; bring(0); bring(1); } }
#ifdef __vita__
static int ahead_main(SceSize n, void *a) { (void)n; (void)a; runs(); return 0; }
#else
static void *ahead_main(void *a) { (void)a; runs(); return NULL; }
#endif

void scar_ahead(int who, int k)        /* who: 0 the game, 1 the picture's first hand. k: 0 at the start of its frame, then the places */
{
    static int up_;
    if (!on || !table()->places) return;
    if (!up_) {
        if (who || k) return;          /* the other threads come first */
        up_ = 1; if (!thread_up()) { on = 0; LOG("AHEAD: no thread\n"); return; }
    }
    if (k && k <= place[who]) return;
    __atomic_store_n(&place[who], k, __ATOMIC_RELEASE);
    up();
}
void scar_ahead_report(void)
{
    if (on && !table()->places) LOG("AHEAD: the list of the code is missing in this build (tools/make_ahead.py)\n");
    if (wakes) LOG("AHEAD: %llu lines of code brought near, %llu times awake\n", (unsigned long long)lines, (unsigned long long)wakes);
}

/* The places: functions that run in every frame, in this order. Each has lines of the cache of its own: make_ahead.py finds by them when it runs */
#define PLACE(who, k, name) void GUEST_FN(name)(R5900Ctx *c); __attribute__((aligned(32))) HLE_FN(name) { if (hle_side() == (who)) scar_ahead(who, k); GUEST_FN(name)(c); }
PLACE(0, 1, scar_at_006cd070)
PLACE(0, 2, scar_at_0075f700)
PLACE(0, 3, scar_at_005166c0)
PLACE(0, 4, scar_at_0040aa30)
PLACE(0, 5, scar_at_006b99f0)
PLACE(0, 6, scar_at_0038f510)
PLACE(0, 7, scar_at_003a3f50)
PLACE(0, 8, scar_at_005b6900)
PLACE(0, 9, scar_at_005929b0)
PLACE(0, 10, scar_at_0039e9a0)
PLACE(0, 11, scar_at_004bca00)
PLACE(0, 12, scar_at_003a43a0)
PLACE(0, 13, scar_at_004bf040)
/* 14: 00675a90, in scar_clean.c */
PLACE(0, 15, scar_at_0039c4b0)
PLACE(0, 16, scar_at_00571160)
PLACE(0, 17, scar_at_004100b0)
PLACE(0, 18, scar_at_003d2ec0)
PLACE(0, 19, scar_at_00430de0)
PLACE(0, 20, scar_at_00726b20)
PLACE(0, 21, scar_at_004e0f60)
PLACE(0, 22, scar_at_00708b60)
PLACE(0, 23, scar_at_004b0fe0)
PLACE(0, 24, scar_at_0056f9b0)
PLACE(0, 25, scar_at_0041e000)
PLACE(0, 26, scar_at_006f3cb0)
PLACE(1, 1, scar_at_00504d90)
PLACE(1, 2, scar_at_006a5e90)
PLACE(1, 3, scar_at_004f5a10)
PLACE(1, 4, scar_at_0060b0c0)
PLACE(1, 5, scar_at_00661fd0)
PLACE(1, 6, scar_at_00632a80)
PLACE(1, 7, scar_at_00653000)
/* (1, 8: 004ece00, in scar_beside.c) */
PLACE(1, 9, scar_at_00631340)
PLACE(1, 10, scar_at_0064f0c0)
PLACE(1, 11, scar_at_004e8e90)
PLACE(1, 12, scar_at_0063ac80)
PLACE(1, 13, scar_at_006388a0)
PLACE(1, 14, scar_at_006384b0)
PLACE(1, 15, scar_at_00637d70)
PLACE(1, 16, scar_at_0064df70)
PLACE(1, 17, scar_at_006de780)
#endif
