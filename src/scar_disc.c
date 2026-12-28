/* scar_disc.c - the game reads its disc from a thread of its own (2 of its 5): sceCdRead starts a read and sceCdSync(0) puts that thread to sleep until
 * it is done, while the main thread goes on playing. The core reads at once instead, with everything stopped: 23 ms for 64 KB from the Vita's card,
 * a missed frame at each piece of the city that is loaded. Here another core reads and only the thread that asked waits, as on the PS2.
 *
 * hooks.def: HOOK(00729158, scar_cdRead) HOOK(00728748, scar_cdSync) HOOK(00728f50, scar_cdDiskReady) HOOK(00729528, scar_cdGetError)
 *
 * --cd-async 2: only while the game is played (scar_budget_playing); in the loading screens and the menus at once, so that they take the time they always took.
 * 1: always; 0, the default: never, everything stopped. The line SPEED of the log says what was read each way and for how long the game stood still. Written against the interfaces of PS2RC (SandstoneDev). */
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "scar_disc.h"
#include "scar_budget.h"
#include "scar_cores.h"
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#else
#include <pthread.h>
#include <semaphore.h>
#include <unistd.h>
#endif

static int on;                                                        /* (the loads then take game time: the way through the menus by --pad misses its places) */
enum {NONE, READING, DONE};
static int state;                                                     /* shared: the game's thread starts and ends, the reader says DONE */
static struct { uint32_t lsn, n; uint8_t *to; int bad; } job;         /* to: the game's memory, or the sound processor's (sceCdReadIOPm) */
static int error;
static uint64_t n_reads, n_sectors, n_waits;
static double longest, waited;
static uint32_t win_apart, win_stop;                                  /* of the window: sectors read apart, and with everything stopped */
static double win_stopped, win_longest;
#ifdef SCAR_TEST_HASH
static double card;                                                   /* PC tests: seconds a sector takes, like the console's card; and the blank to start at */
static uint32_t from_blank;
#define READY (hle_frame >= from_blank)
static void as_slow(uint32_t n) { if (card > 0) usleep((useconds_t)(card * n * 1e6)); }
#else
#define as_slow(n) ((void)0)
#define READY 1
#endif

int scar_disc_option(const char *name, const char *v)
{
#ifdef SCAR_TEST_HASH
    if (!strcmp(name, "--card-us")) { card = atof(v) / 1e6; return 1; }
    if (!strcmp(name, "--disc-from")) { from_blank = (uint32_t)atoi(v); return 1; }
#endif
    if (strcmp(name, "--cd-async")) return 0;
    on = atoi(v);
    return 1;
}

static void read_job(void)
{
    int bad = 0;
    for (uint32_t k = 0; k < job.n; k += 32)                          /* in parts: the music's own reads get in between */
        bad |= hle_disc_read_lsn_quiet(job.lsn + k, job.n - k < 32 ? job.n - k : 32, job.to + 2048 * k);
    as_slow(job.n);
    job.bad = bad;
    __atomic_store_n(&state, DONE, __ATOMIC_RELEASE);
}
#ifdef __vita__
static SceUID go = -1;
static int reader(SceSize n, void *a) { (void)n; (void)a; for (;;) { if (sceKernelWaitSema(go, 1, NULL) < 0) return 0; read_job(); } }
static int up(void)
{
    static int tried;
    if (!tried) {
        tried = 1;
        go = sceKernelCreateSema("scar_disc_go", 0, 0, 1, NULL);
        const SceUID th = go < 0 ? -1 : sceKernelCreateThread("scar_disc", reader, 0x10000100, 0x8000, 0, scar_core4_or(SCE_KERNEL_CPU_MASK_USER_1), NULL);
        const int e = th < 0 ? th : sceKernelStartThread(th, 0, NULL);
        if (e < 0) { LOG("DISC: no thread of its own (%08x): read at once\n", (unsigned)e); on = 0; }
        else LOG("DISC: read on core %d while the game goes on\n", scar_core4() ? 3 : 1);
    }
    return on;
}
static void start(void) { sceKernelSignalSema(go, 1); }
static void rest(void) { sceKernelDelayThread(500); }
#else
static sem_t go;
static void *reader(void *a) { (void)a; for (;;) { while (sem_wait(&go)) {} read_job(); } return NULL; }
static int up(void)
{
    static int tried;
    pthread_t th;
    if (!tried) { tried = 1; if (sem_init(&go, 0, 0) || pthread_create(&th, NULL, reader, NULL)) on = 0; }
    return on;
}
static void start(void) { sem_post(&go); }
static void rest(void) { usleep(500); }
#endif
static int busy(void) { return __atomic_load_n(&state, __ATOMIC_ACQUIRE) == READING; }

HLE_SCE(sceCdCallback);                                               /* the core's (hle_sce.c) */
HLE_SCE(sceCdRead);

/* the game's thread: takes the end of the read in, with the callback the PS2's library calls then */
static void end(R5900Ctx *c)
{
    if (state == NONE) return;
    while (busy()) rest();
    state = NONE;
    error = job.bad ? 0x30 : 0;                                       /* SCECdErREAD */
    if (job.bad) LOG("DISC: sectors %u to %u: not in the disc map\n", (unsigned)job.lsn, (unsigned)(job.lsn + job.n - 1));
    if (job.to >= hle_ram && job.to < hle_ram + HLE_RAM_SIZE) hle_ram_wrote(job.to, job.n * 2048);
    const R5900Ctx keep = *c;
    c->r[4].d[0] = 0;                                                 /* the callback is the core's: take it out, put it back */
    HLE_CALL(sceCdCallback)(c);
    const uint32_t cb = c->r[2].w[0];
    c->r[4].d[0] = cb;
    HLE_CALL(sceCdCallback)(c);
    *c = keep;
    if (cb) hle_call_intr(cb, 1, (uint32_t)c->r[28].d[0]);
}

/* 1: the read is on its way, the game goes on until it asks with sceCdSync. 0: to be done at once */
int scar_disc_start(R5900Ctx *c, uint32_t lsn, uint32_t n, uint8_t *to)
{
    end(c);
    error = 0;
    if (!on || !READY || !n || n > 0x4000 || (on == 2 && !scar_budget_playing()) || !up()) return 0;
    job.lsn = lsn; job.n = n; job.to = to;
    n_reads++;
    n_sectors += n;
    win_apart += n;
    __atomic_store_n(&state, READING, __ATOMIC_RELEASE);
    start();
    return 1;
}
/* a read of n sectors that was done at once, since t */
static double all_stopped;
double scar_disc_spent(void) { return (all_stopped + waited) * 1e3; }
void scar_disc_stopped(uint32_t n, double t)
{
    as_slow(n);
    const double d = hle_host_seconds() - t;
    win_stop += n;
    win_stopped += d;
    all_stopped += d;
    if (d > win_longest) win_longest = d;
}

HLE_FN(scar_cdRead)
{
    const uint32_t lsn = ARG(0), n = ARG(1), buf = ARG(2) & 0x1FFFFFFF, mode = ARG(3);
    if (n && n <= 0x4000 && buf >= 0x4000 && buf <= HLE_RAM_SIZE - n * 2048 && !(mode && (gw(mode) >> 16 & 255))) {
        hle_ram_writing(hle_ram + buf, n * 2048);
        if (scar_disc_start(c, lsn, n, hle_ram + buf)) { RET(1); return; }
    } else end(c);
    const double t = hle_host_seconds();
    HLE_CALL(sceCdRead)(c);
    scar_disc_stopped(n, t);
}

/* sceCdSync(0): sleeps until the read is done; (1): 1 while it goes on */
HLE_FN(scar_cdSync)
{
    if (ARG(0) == 1 && busy()) { RET(1); return; }
    if (busy() && !hle_in_intr) {
        const double t = hle_host_seconds();
        n_waits++;
        while (busy()) {
            const double now = hle_host_seconds();
            hle_alarm_add(hle_vtime + EE_HZ / 1000, 0, 0, 0, ALARM_THREAD_DELAY, hle_cur->id);
            hle_block(WK_DELAY, 0);
            if (busy() && hle_host_seconds() - now < 0.0005) rest();  /* nobody else had anything to do: the game's clock must not run away */
        }
        const double d = hle_host_seconds() - t;
        waited += d;
        if (d > longest) longest = d;
    }
    end(c);
    RET(0);
}
HLE_FN(scar_cdDiskReady) { RET(busy() ? 6 : 2); }                     /* SCECdNotReady, SCECdComplete */
HLE_FN(scar_cdGetError) { RET(error); }

void scar_disc_report(void)
{
    if (n_reads) LOG("DISC: %llu reads, %llu KB while the game went on; %llu waits, %.1f s in all, the longest %.0f ms\n", (unsigned long long)n_reads,
                     (unsigned long long)n_sectors * 2, (unsigned long long)n_waits, waited, longest * 1000);
}

void scar_disc_window(void)
{
    if (win_apart || win_stop) LOG(", disc %u KB apart, %u KB with the game stopped %.1f ms (max %.1f)", (unsigned)win_apart * 2, (unsigned)win_stop * 2, win_stopped * 1000, win_longest * 1000);
    win_apart = win_stop = 0;
    win_stopped = win_longest = 0;
}
