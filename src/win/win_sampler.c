/* win_sampler.c - Windows x64 layer: where does the time go? A thread stops the main thread about every millisecond,
 * notes the call stack and, at the end of the window, writes two tables (win_symbols.c names them): the time inside each function
 * itself, with the callers and the hottest addresses of the first ones, and the time with everything it calls.
 *
 * SCAR_SAMPLE_STACKS names a third file: one line per sample, the whole stack, innermost first (tools/stack_zones.py).
 * Off unless SCAR_SAMPLE names the output file. SCAR_SAMPLE_FROM / SCAR_SAMPLE_TO: the window, in seconds of game time. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dlfcn.h"
#include "hle.h"

#define SLOTS 65536
typedef struct { const char *name; uint32_t n, stamp; } Hit;
static Hit hit[SLOTS], incl[SLOTS], pair[SLOTS], addr[SLOTS];   /* self, inclusive, "function < caller", address */
static uint32_t total, lost;
#define DEPTH 64
static HANDLE game;
static const char *out;
static FILE *stacks;
static double from, to = 30;

static void finish(void);
static Hit *count(Hit *t, const char *s)
{
    size_t h = ((size_t)s * 2654435761u >> 7) % SLOTS;
    for (int i = 0; i < 64; i++, h = (h + 1) % SLOTS)
        if (!t[h].name || t[h].name == s) { t[h].name = s; return &t[h]; }
    lost++;
    return NULL;
}
static const char *name_of(uint64_t pc)
{
    Dl_info di;
    return dladdr((void *)pc, &di) && di.dli_sname ? di.dli_sname : "(outside the program)";
}
static DWORD WINAPI sampler(void *u)
{
    (void)u;
    /* Sleep(1) is 15 ms without this; loaded by hand, so nothing more has to be linked */
    HMODULE mm = LoadLibraryA("winmm.dll");
    UINT (WINAPI *period)(UINT) = mm ? (UINT (WINAPI *)(UINT))(void *)GetProcAddress(mm, "timeBeginPeriod") : NULL;
    if (period) period(1);
    for (;;) {
        Sleep(1);
        double t = hle_frame / 59.94;
        if (t < from) continue;
        if (t > to) break;
        CONTEXT c;
        memset(&c, 0, sizeof c);
        c.ContextFlags = CONTEXT_CONTROL;
        if (SuspendThread(game) == (DWORD)-1) continue;
        int ok = GetThreadContext(game, &c), n = 0;
        uint64_t pc[DEPTH];
        while (ok && n < DEPTH && c.Rip) {                      /* only reads the stopped thread's stack */
            DWORD64 base, frame;
            void *data;
            pc[n++] = c.Rip;
            PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(c.Rip, &base, NULL);
            if (!f) break;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, f, &c, &data, &frame, NULL);
        }
        ResumeThread(game);                                     /* names are looked up only after it runs again */
        if (!n) { lost++; continue; }
        const char *self = name_of(pc[0]);
        Hit *e = count(hit, self);
        if (e) e->n++;
        if ((e = count(addr, (const char *)pc[0]))) e->n++;
        for (int k = 0; k < n; k++) {
            const char *s = name_of(pc[k]);
            if (stacks) fprintf(stacks, k ? " %s" : "%s", s);
            if (k == 1 && (e = count(pair, (const char *)((uint64_t)self << 32 | (uint32_t)(uint64_t)s)))) e->n++;
            if ((e = count(incl, s)) && e->stamp != total + 1) e->stamp = total + 1, e->n++;   /* recursion: once */
        }
        if (stacks) fputc('\n', stacks);
        total++;
    }
    if (stacks) fclose(stacks);
    finish();                                                   /* the runtime leaves without atexit */
    return 0;
}

static int cmp(const void *a, const void *b)
{
    uint32_t x = ((const Hit *)a)->n, y = ((const Hit *)b)->n;
    return x < y ? 1 : x > y ? -1 : 0;
}

static void table(FILE *f, const char *title, Hit *t, int max)
{
    qsort(t, SLOTS, sizeof t[0], cmp);
    fprintf(f, "\n== %s\n", title);
    for (int i = 0; i < max && t[i].n; i++) {
        fprintf(f, "%u %.2f ", t[i].n, 100.0 * t[i].n / total);
        if (t == addr) fprintf(f, "%llx %s\n", (unsigned long long)(size_t)t[i].name, name_of((size_t)t[i].name));
        else if (t == pair) fprintf(f, "%s < %s\n", (const char *)((uint64_t)t[i].name >> 32), (const char *)(uint64_t)(uint32_t)(uint64_t)t[i].name);
        else fprintf(f, "%s\n", t[i].name);
    }
}

static void finish(void)                                        /* (names are below 4 GB: the image base is 0x400000) */
{
    FILE *f = fopen(out, "w");
    if (!f) return;
    fprintf(f, "samples %u, lost %u\n", total, lost);
    table(f, "self", hit, 400);
    table(f, "inclusive", incl, 400);
    table(f, "function < caller", pair, 80);
    table(f, "address", addr, 40);
    fclose(f);
}

__attribute__((constructor)) static void start(void)
{
    const char *a = getenv("SCAR_SAMPLE_FROM"), *b = getenv("SCAR_SAMPLE_TO");
    out = getenv("SCAR_SAMPLE");
    if (!out || !*out) return;
    if (getenv("SCAR_SAMPLE_STACKS")) stacks = fopen(getenv("SCAR_SAMPLE_STACKS"), "w");
    if (a) from = atof(a);
    if (b) to = atof(b);
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &game, 0, FALSE, DUPLICATE_SAME_ACCESS)) return;
    CloseHandle(CreateThread(NULL, 0, sampler, NULL, 0, NULL));
}
