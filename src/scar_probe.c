/* scar_probe.c - see scar_probe.h. Written against the interfaces of PS2RC (SandstoneDev). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "scar_probe.h"
#include "scar_tag.h"

static double from = -1, to = -1;

int scar_probe_option(const char *name, const char *v)
{
    if (strcmp(name, "--probe-pc")) return 0;
    if (sscanf(v, "%lf-%lf", &from, &to) != 2) { LOG("PROBE: %s needs FROM-TO\n", name); from = -1; }
    return 1;
}

#ifndef SCAR_TAGS
void scar_probe_frame(void)
{
    if (from >= 0) { LOG("PROBE: this is not a measuring build\n"); from = -1; }
}
void scar_probe_report(void) {}
void scar_probe_now(void) {}
#else

/* ------------------------------------------------------------------ the side stacks, one per host stack */
#define SLOTS 64
#define SLOT 1024                                             /* functions deep */
static uint32_t side[SLOTS][SLOT];
static uintptr_t side_of[SLOTS];
static int nside = 1;                                         /* 0: before the first guest thread, and when all are taken */
uint32_t *volatile scar_tag = side[0];

__attribute__((noinline)) void scar_tag_new(void)
{
    uintptr_t key = (uintptr_t)__builtin_frame_address(0);    /* the same at every start on the same host stack */
    int i = 1;
    while (i < nside && side_of[i] != key) i++;
    if (i == SLOTS) i = 0;
    else if (i == nside) side_of[nside++] = key;
    scar_tag = side[i];
}

#ifdef SCAR_ORDER
/* ------------------------------------------------------------------ calls: "caller callee count" lines in calls.txt, for tools/make_order.py.
   PS2RC_CALLS=FROM-TO, in vertical blanks */
#define EDGES (1u << 19)
static struct { uint32_t from, to; uint64_t n; } edge[EDGES];
void scar_edge(const uint32_t *caller, uint32_t callee)
{
    static uint64_t lo, hi;
    if (!hi) {
        const char *e = getenv("PS2RC_CALLS");
        unsigned long long a = 0, b = ~0ull;
        if (e) sscanf(e, "%llu-%llu", &a, &b);
        lo = a; hi = b;
    }
    if (hle_frame < lo || hle_frame >= hi) return;
    const uint32_t from = (caller - side[0]) % SLOT ? caller[-1] : 0;
    uint32_t k = (from * 0x9E3779B1u ^ callee * 0x85EBCA6Bu) >> 13;
    for (int i = 0; i < 64; i++, k = (k + 1) & (EDGES - 1)) {
        if (!edge[k].n) { edge[k].from = from; edge[k].to = callee; }
        if (edge[k].from == from && edge[k].to == callee) { edge[k].n++; return; }
    }
}
static void edges_write(void)
{
    FILE *f = fopen("calls.txt", "w");
    for (uint32_t k = 0; f && k < EDGES; k++) if (edge[k].n) fprintf(f, "%08x %08x %llu\n", (unsigned)edge[k].from, (unsigned)edge[k].to, (unsigned long long)edge[k].n);
    LOG("PROBE: calls.txt %s\n", f && !fclose(f) ? "written" : "NOT WRITTEN");
}
#endif

/* ------------------------------------------------------------------ the samples */
#ifdef HLE_VITA
#include <psp2/kernel/threadmgr.h>
#include "hle_pack.h"
#define OUT "ux0:data/scarfacewiy/logs/stacks-%u.txt"
#define NAP() sceKernelDelayThread(4000)                       /* CAP samples: 48 s, the mansion's fight at 180 ms a frame */
#elif !defined(_WIN32)
#include <pthread.h>
#include <unistd.h>
#define OUT "stacks-%u.txt"
#define NAP() usleep(1000)
#else
#include <windows.h>
#define OUT "stacks-%u.txt"
#define NAP() Sleep(1)
#endif
#include "hle_prof.h"

#define CAP 12000
#define KEEP 46
typedef struct { uint16_t zone, n; uint32_t fn[KEEP]; } Sample;
static Sample *smp;
static volatile uint32_t n_smp;
static volatile int stop, done;
static int tried;

static void take(Sample *s)
{
    uint32_t *top = scar_tag;                                 /* always inside side[]: safe to read while the game runs on */
    size_t n = (size_t)(top - side[0]) % SLOT;
    s->zone = hle_pz_game;
    s->n = (uint16_t)(n < KEEP ? n : KEEP);
    for (int i = 0; i < s->n; i++) s->fn[i] = ((volatile uint32_t *)top)[-1 - i];
}

#ifdef HLE_VITA
static int sampler(SceSize an, void *a)
#elif !defined(_WIN32)
static void *sampler(void *a)
#else
static DWORD WINAPI sampler(void *a)
#endif
{
    while (!stop && n_smp < CAP) {
        NAP();
        take(&smp[n_smp]);
        n_smp++;
    }
    done = 1;
    return 0;
}

/* the player asks for ten seconds of samples (L1 + R1 + START in a measuring build); each time a file of its own */
static int asked;
void scar_probe_now(void)
{
    if (from >= 0 && !asked) return;                          /* the times of --probe-pc rule */
    if (smp) return;
    from = (double)hle_frame / 59.94;
    to = from + 10;
    asked = 1;
    tried = stop = done = 0;
    n_smp = 0;
    LOG("PROBE: ten seconds of samples from blank %llu on\n", (unsigned long long)hle_frame);
}

void scar_probe_frame(void)
{
    if (from < 0) return;
    double t = (double)hle_frame / 59.94;
    if (asked && smp && t >= to) {
        scar_probe_report();
        free(smp);
        smp = NULL;
        return;
    }    if (t >= to) stop = 1;
    if (tried || t < from) return;
    tried = 1;
    if (!(smp = malloc(CAP * sizeof *smp))) { LOG("PROBE: left out, no memory\n"); return; }
#ifdef HLE_VITA
    SceUID th = sceKernelCreateThread("scar_probe", sampler, 0x10000100, 0x4000, 0, SCE_KERNEL_CPU_MASK_USER_1, NULL);
    int e = th < 0 ? th : sceKernelStartThread(th, 0, NULL);
    if (e < 0) { LOG("PROBE: left out, no thread (%08x)\n", (unsigned)e); free(smp); smp = NULL; }
#elif !defined(_WIN32)
    pthread_t th;
    if (pthread_create(&th, NULL, sampler, NULL)) { LOG("PROBE: left out, no thread\n"); free(smp); smp = NULL; } else pthread_detach(th);
#else
    HANDLE th = CreateThread(NULL, 0, sampler, NULL, 0, NULL);
    if (th) CloseHandle(th); else { free(smp); smp = NULL; }
#endif
}

void scar_probe_report(void)
{
#ifdef SCAR_ORDER
    edges_write();
#endif
    if (!smp) return;
    stop = 1;
    for (int i = 0; i < 200 && !done; i++) NAP();
    if (!done) { LOG("PROBE: the thread does not end\n"); return; }
    char name[64];
    snprintf(name, sizeof name, OUT, (unsigned)n_smp);              /* (a name of its own: the log tells it) */
    FILE *f = fopen(name, "w");
    if (f) setvbuf(f, NULL, _IOFBF, 65536);
    for (uint32_t i = 0; f && i < n_smp; i++) {
        fprintf(f, "zone_%u", smp[i].zone);
        for (int k = 0; k < smp[i].n; k++) fprintf(f, " fn_%08x", (unsigned)smp[i].fn[k]);
        fputc('\n', f);
    }
    int ok = f && !ferror(f);
    if (f) ok = !fclose(f) && ok;
    LOG("PROBE: %u samples, %d side stacks, %s %s\n", (unsigned)n_smp, nside, name, ok ? "written" : "NOT WRITTEN");
}
#endif
