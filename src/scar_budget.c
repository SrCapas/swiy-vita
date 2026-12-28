/* scar_budget.c - the game limits two kinds of work by the clock, a few milliseconds a frame each, and does the rest in the next frames:
 *   the thinking of people (0x57dac0): they are sorted by a turn that grows faster near the camera and in sight; each one thinks (senses, choice of what to do) until
 *     3 ms are gone, the others only go on with what they were doing. Nobody waits more than 334 ms;
 *   the pieces of the city that arrive from the disc (0x5180d0, and the loader's own task, which looks at the clock 0x7619f0 between pieces of work and hands back the turn): 5 ms, and 33 ms in the loading screens.
 * The clock they read is the core's, which goes by the rounds of the game's loops and all but stands still while the game computes: 11 people took 1 ms of it
 * instead of 10. So the limits never came: everybody thought in every frame, and a piece of city was unpacked in one go. Here those places alone read the real clock;
 * the rest of the game keeps the core's. What is done with the time is the game's own code.
 *
 * hooks.def: HOOK(0057dac0, scar_think_turn) HOOK(003a2070, scar_think) HOOK(007619a0, scar_clock_us) HOOK(00761a30, scar_clock_ms)
 *            HOOK(005180d0, scar_load_turn) HOOK(007619f0, scar_clock_load) HOOK(0048d110, scar_cars_turn)
 *            HOOK(0048cce0, scar_streets)
 *
 * --think-us N, --load-us N: the limits, in microseconds of the console; 0: as before, by the core's clock. For people the game's own, 3000. For the city 8000, more than
 * its 5000: a street that arrives late would be seen, and 8 ms are enough not to feel it (driving on the PC the lists of draws stay as long as without a limit).
 * It moves between 5 (3 with --beside) and 12 ms with what the frames leave (load_fits).
 * Not deterministic: how much fits in a turn depends on the console. Written against the interfaces of PS2RC (SandstoneDev). */
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "scar_budget.h"
#include "scar_beside.h"
#include "scar_cores.h"
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#else
#include <time.h>
#endif

#define RAM(a) ((a) & (HLE_RAM_SIZE - 1))
#define THINK_US 3000u                 /* the numbers in the game's code */
#define LOAD_US 5000u
static uint32_t think_us = THINK_US, load_us = 8000;
static int street = -1;                /* --street, see below */
#ifdef SCAR_TEST_HASH
static double slower = 1;              /* PC tests: the console's time for one of ours; and the blank the limits start at */
static uint32_t from_blank;
static uint32_t each, each_us;         /* --think-each N: no clock at all: each person who thinks took N us; a run can be repeated */
#define READY (hle_frame >= from_blank)
#else
#define slower 1
#define READY 1
#endif

double hle_host_seconds(void);
static uint32_t now_us(void)
{
#ifdef SCAR_TEST_HASH
    if (each) return each_us;
#endif
    return (uint32_t)(uint64_t)(hle_host_seconds() * slower * 1e6);
}
#ifdef SCAR_TEST_HASH
volatile double scar_model_ms[2] = {-1};      /* the CPU's model (qemu, tools) writes here, when this is asked: what the frames took so far; what the game's thread ran of it */
__attribute__((noinline)) double scar_model_clock(void) { __asm__ volatile(""); return scar_model_ms[0]; }
static uint32_t load_clock(void)
{
    const double t = scar_model_clock();
    static double more; static int own_time; static uint64_t from;      /* SCAR_MODEL_FROM=blank: the tests' way into the city is made for the PC's clock */
    if (!from) { const char *e = getenv("SCAR_MODEL_FROM"); from = e ? strtoull(e, NULL, 10) : 1; }
    if (t >= 0 && hle_frame >= from) {
        if (!own_time) own_time = 1, more = hle_host_seconds() * slower * 1e3 - t;
        return (uint32_t)(uint64_t)((t + more) * 1e3);
    }
    return each && slower == 1 ? each_us : (uint32_t)(uint64_t)(hle_host_seconds() * slower * 1e6);
}
#else
#define load_clock now_us
#endif
/* What this thread ran so far, in microseconds, without what it waited: for the picture, for the next blank */
static uint32_t ran_us(void)
{
#ifdef SCAR_TEST_HASH
    if (scar_model_clock() >= 0) return (uint32_t)(uint64_t)(scar_model_ms[1] * 1e3);
#endif
#ifdef __vita__
    SceKernelThreadInfo t;
    memset(&t, 0, sizeof t);
    t.size = sizeof t;
    return sceKernelGetThreadInfo(sceKernelGetThreadId(), &t) < 0 ? 0 : (uint32_t)t.runClocks;
#else
    struct timespec t;
    return clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) ? 0 : (uint32_t)((uint64_t)t.tv_sec * 1000000 + (uint64_t)t.tv_nsec / 1000);
#endif
}
/* What the loader may take of a frame: what the game's thread leaves of it, by what it ran in the last ones without the loader. At most 12 ms: the city comes in faster where
   there is room. At least the game's own 5 ms; with the picture on other cores (scar_beside.c) 3, for there a frame is in time but for the loader. (Where the
   frames took 50 ms 5 of each were 100 a second; 3 of each are 90 when they take 33.) */
#define LOAD_MOST 12000u
#define LOAD_FRAME 31500u              /* a frame of 33.4 ms, less what the system takes */
static uint32_t load_now, load_last;   /* load_last: what the last turn took */
static void load_fits(uint32_t t)      /* t: the start of a turn */
{
    static uint32_t last, last_ran, busy;
    const uint32_t frame = t - last, ran = ran_us(), mine = ran - last_ran;
#ifdef SCAR_BESIDE
    const uint32_t least = scar_beside ? 3000 : LOAD_US;
#else
    const uint32_t least = LOAD_US;
#endif
    last = t; last_ran = ran;
    if (!load_now) load_now = load_us;
    if (load_us <= LOAD_US || frame > 1000000u) { load_now = load_us; return; }
    const uint32_t own = mine > frame + frame / 4 || mine <= load_last ? frame > load_last ? frame - load_last : 0 : mine - load_last;      /* (no such count: all of the frame) */
    busy = own > busy ? own : busy - (busy - own) / 8;                /* the worst of the last ones, forgotten slowly */
    load_now = busy + least >= LOAD_FRAME ? least : LOAD_FRAME - busy < LOAD_MOST ? LOAD_FRAME - busy : LOAD_MOST;
}
static uint32_t word(uint32_t a) { uint32_t v; memcpy(&v, hle_ram + RAM(a), 4); return v; }
#ifdef SCAR_BESIDE
#define SP(c) (hle_side() ? 1 : (c)->r[29].w[0])      /* the picture's part (src/scar_beside.c) has the same stack addresses: never one of these */
#else
#define SP(c) ((c)->r[29].w[0])
#endif

int scar_budget_option(const char *name, const char *v)
{
    if (!strcmp(name, "--think-us")) { think_us = (uint32_t)atoi(v); return 1; }
    if (!strcmp(name, "--street")) { street = atoi(v); return 1; }
    if (!strcmp(name, "--load-us")) { load_us = (uint32_t)atoi(v); return 1; }
#ifdef SCAR_TEST_HASH
    if (!strcmp(name, "--slower")) { slower = atof(v); return 1; }
    if (!strcmp(name, "--think-each")) { each = (uint32_t)atoi(v); return 1; }
    if (!strcmp(name, "--budget-from")) { from_blank = (uint32_t)atoi(v); return 1; }
#endif
    return 0;
}

/* of the window */
static uint64_t load_all, think_all;            /* us since the start */
void scar_budget_spent(double *city, double *think) { *city = load_all / 1e3; *think = think_all / 1e3; }
static uint32_t frames, people, thought, cars, think_sum, think_max, load_sum, load_max;

/* ---- the clock, for the functions whose frame of the stack it is called from: nothing they call sees it */
static uint32_t think_sp, load_sp;
void GUEST_FN(scar_clock_us)(R5900Ctx *c);
HLE_FN(scar_clock_us)
{
    const uint32_t sp = SP(c);
    GUEST_FN(scar_clock_us)(c);
    if (sp == think_sp) c->r[2].d[0] = (uint64_t)(int64_t)(int32_t)(uint32_t)((uint64_t)now_us() * THINK_US / think_us);
    else if (sp == load_sp) c->r[2].d[0] = (uint64_t)(int64_t)(int32_t)(uint32_t)((uint64_t)load_clock() * LOAD_US / load_now);
}
void GUEST_FN(scar_clock_ms)(R5900Ctx *c);
HLE_FN(scar_clock_ms)                                                 /* 0x5ef9b0, called by the turn of the loader: sets free what the streets behind had */
{
    const uint32_t sp = SP(c);
    GUEST_FN(scar_clock_ms)(c);
    if (load_sp && sp == load_sp - 352) c->r[2].d[0] = load_clock() / 1000;
}

/* ---- people */
void GUEST_FN(scar_think)(R5900Ctx *c);
HLE_FN(scar_think)                                                    /* (person, time, thinks) */
{
#ifdef SCAR_TEST_HASH
    const int thinks = c->r[6].w[0] != 0;
#endif
    people++;
    thought += c->r[6].w[0] != 0;
    GUEST_FN(scar_think)(c);
#ifdef SCAR_TEST_HASH
    each_us += thinks ? each : 0;
#endif
}
void GUEST_FN(scar_think_turn)(R5900Ctx *c);
HLE_FN(scar_think_turn)
{
    const uint32_t from = now_us();
    if (think_us && READY) think_sp = SP(c) - 240;
    GUEST_FN(scar_think_turn)(c);
    think_sp = 0;
    const uint32_t d = now_us() - from;
    frames++;
    think_sum += d; think_all += d;
    if (d > think_max) think_max = d;
}
void GUEST_FN(scar_cars_turn)(R5900Ctx *c);
HLE_FN(scar_cars_turn)                                                /* the list of cars at +180: how many at +56 */
{
    int16_t n;
    memcpy(&n, hle_ram + RAM(word(c->r[4].w[0] + 180) + 56), 2);
    cars += n;
    GUEST_FN(scar_cars_turn)(c);
}

/* ---- how full the streets are. 0x48cce0, once a frame, has somebody walk or drive in while there are fewer than the place wants: cars at +60, people at +68. When the
   game runs under 18 frames a second the game itself (the PS2's) wants no more than 5 cars and 3 people. That brake comes too late for 30 frames, so here is one of four
   steps, down to half of what the place wants (4 and 4 in most streets), taken one by one while frames take too long, and back again when there is time. Nobody is taken
   away: those who leave are not followed by others. Missions, gangs, the police and shops have their people from elsewhere and are not touched.
   --street -1, the default: in steps, but always full if the fourth core is open or the clock is faster than the Vita's own; 0: always full, as on the PS2;
   1 to 4: always that step. */
#define FASTER 470                     /* MHz; the game asks for 444 */
#define STEPS 4
static int step, step_most, room_, mhz;
static uint32_t cars_wanted, cars_let, people_wanted, people_let, street_n;
static void step_goes(void)            /* once a frame */
{
    static double last, sum; static int n, good, patience = 8, since_back = 1000;
    const double t = hle_host_seconds() * slower, d = t - last;
    last = t;
    if (!(street_n++ & 511)) {
        const int m = scar_cpu_mhz();
        if (m && (!mhz || (m > FASTER) != (mhz > FASTER))) LOG("CORES: the clock is %d MHz, measured\n", m);
        mhz = m;
    }
    room_ = scar_core4() || mhz > FASTER;
    if (street >= 0 || room_) { step = street > STEPS ? STEPS : street > 0 ? street : 0; n = 0; sum = 0; return; }
    if (d > 0.2) { n = 0; sum = 0; return; }                          /* a pause, a loading screen */
    sum += d;
    if (++n < 32) return;
    const double ms = sum * 1e3 / n;
    n = 0; sum = 0; since_back++;
    if (ms > 34.5) {
        good = 0;
        if (step < STEPS) step++;
        if (since_back < 16) { since_back = 1000; if (patience < 64) patience *= 2; }      /* it was too early: longer the next time */
    } else if (ms > 33.8) good = 0;
    else if (step && ++good >= patience) { step--; good = 0; since_back = 0; }
}
static uint32_t let(uint32_t at, int early, uint32_t *wanted, uint32_t *is)      /* early: a step of 1 already counts */
{
    const int32_t w = (int32_t)word(at), v = w > 1 ? w - (w / 2 * step + early) / STEPS : w;
    *wanted += (uint32_t)w; *is += (uint32_t)v;
    if (v != w) { memcpy(hle_ram + RAM(at), &v, 4); HLE_NOTE(hle_ram + RAM(at), 4); }
    return (uint32_t)v;
}
void GUEST_FN(scar_streets)(R5900Ctx *c);
HLE_FN(scar_streets)
{
    const uint32_t who = c->r[4].w[0], w_cars = word(who + 60), w_people = word(who + 68);
    step_goes();
    if (step > step_most) step_most = step;
    const uint32_t cars_ = let(who + 60, 0, &cars_wanted, &cars_let), people_ = let(who + 68, step ? STEPS - 1 : 0, &people_wanted, &people_let);
    GUEST_FN(scar_streets)(c);
    if (cars_ != w_cars && word(who + 60) == cars_) { memcpy(hle_ram + RAM(who + 60), &w_cars, 4); HLE_NOTE(hle_ram + RAM(who + 60), 4); }
    if (people_ != w_people && word(who + 68) == people_) { memcpy(hle_ram + RAM(who + 68), &w_people, 4); HLE_NOTE(hle_ram + RAM(who + 68), 4); }
}
void scar_streets_line(void)
{
    static uint32_t from;
    const uint32_t n = street_n - from;
    if (!n) return;
    LOG("STREET step %d (most %d)%s: cars %.1f of %.1f, people %.1f of %.1f\n", step, step_most, room_ ? ", full: the fourth core or a faster clock" : "",
        (double)cars_let / n, (double)cars_wanted / n, (double)people_let / n, (double)people_wanted / n);
    from = street_n; step_most = step; cars_wanted = cars_let = people_wanted = people_let = 0;
}

/* ---- the city */
static uint64_t played;                                               /* the last blank with the small limit */
int scar_budget_playing(void) { return played && hle_frame - played < 30; }
void GUEST_FN(scar_load_turn)(R5900Ctx *c);
HLE_FN(scar_load_turn)
{
    const uint32_t from = load_clock();
    const int small = word(word(0x832440u) + 4) <= LOAD_US;
    if (small) played = hle_frame;
    if (load_us) load_fits(from);
    if (load_us && READY && small) load_sp = SP(c) - 176;      /* not in the loading screens */
    GUEST_FN(scar_load_turn)(c);
    load_sp = 0;
    const uint32_t d = load_clock() - from;
    load_sum += d; load_all += d;
    load_last = d;
    if (d > load_max) load_max = d;
#ifdef SCAR_TEST_HASH
    {   /* SCAR_LOADS=1: the turns of the loader, 100 at a time */
        static int on, n; static uint32_t sum, most; static uint64_t at;
        if (!on) on = getenv("SCAR_LOADS") ? 1 : 2;
        sum += d; if (d > most) most = d;
        if (on == 1 && ++n % 100 == 0) { fprintf(stderr, "LOADS blank %llu: %.2f ms a turn, most %.2f, limit %.1f, small %d, %llu blanks\n", (unsigned long long)hle_frame, sum / 1e5, most / 1e3, load_now / 1e3, small, (unsigned long long)(hle_frame - at)); sum = most = 0; at = hle_frame; }
    }
#endif
}
void GUEST_FN(scar_clock_load)(R5900Ctx *c);
HLE_FN(scar_clock_load)                                               /* read when the loader's task gets its turn, and by it between pieces of work */
{
    if (load_sp && SP(c) != 1) { c->r[2].d[0] = (uint64_t)load_clock() * LOAD_US / load_now; return; }
    GUEST_FN(scar_clock_load)(c);
}

void scar_budget_window(void)
{
    if (!frames) return;
    LOG(", people %.1f (%.1f think, %.2f ms, max %.1f), cars %.1f, city %.2f ms (max %.1f)", (double)people / frames, (double)thought / frames, think_sum / 1000.0 / frames,
        think_max / 1000.0, (double)cars / frames, load_sum / 1000.0 / frames, load_max / 1000.0);
    frames = people = thought = cars = think_sum = think_max = load_sum = load_max = 0;
}
