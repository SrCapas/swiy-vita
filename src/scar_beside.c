/* scar_beside.c - see scar_beside.h. Written against the interfaces of PS2RC (SandstoneDev). */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __vita__
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#else
#include <fenv.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#endif
#include "hle.h"
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif
#include "scar_beside.h"
#include "scar_near.h"
#include "scar_ahead.h"
#include "scar_budget.h"
#include "scar_cores.h"
#include "scar_draw.h"
#include "scar_engine.h"

#ifndef SCAR_BESIDE                     /* built without build.py --beside: the converted code does not mark what it writes, and nothing of this is there */
int scar_beside;
int scar_beside_option(const char *name, const char *v)
{
    if (strncmp(name, "--beside", 8)) return 0;
    if (atoi(v) && !strcmp(name, "--beside")) LOG("BESIDE: not in this build\n");
    return 1;
}
void scar_beside_report(void) {}
void scar_beside_spent(double ms[3]) { ms[0] = ms[1] = ms[2] = 0; }
int scar_beside_inside(void) { return 0; }
void scar_beside_settle(void) {}
void scar_beside_rest(void) {}
#else

#define STACK_END HLE_RAM_SIZE
#define RAM(a) ((a) & (HLE_RAM_SIZE - 1))

int scar_beside;
static int help = 1;                   /* --beside-help 0: no helper for the copies */
static int core = 1;                   /* --beside-core: the Vita's core for the picture's part (0 has the game, 2 gives the lists to the GPU) */
uintptr_t hle_beside_stack, hle_beside_stack2;
int hle_side(void)
{
    uintptr_t sp;
#ifdef __arm__
    __asm__("mov %0, sp" : "=r"(sp));
#else
    __asm__("mov %%rsp, %0" : "=r"(sp));
#endif
    return sp - hle_beside_stack < HLE_BESIDE_STACK ? 1 : sp - hle_beside_stack2 < HLE_BESIDE_STACK ? 2 : 0;
}
static int halves;                     /* --beside-halves 1: the picture by two threads, see picture_halves() */
static int seen_first;                 /* --beside-seen 1: what is seen (004ecf40) is the picture's side's too, see the look at what is seen */
int scar_beside_lists = 3;             /* --beside-lists: the core that gives the lists to the GPU, 1 or 2, before the picture's hands; 3: any core that has nothing to do, after them.
                                          On core 1 all of a list's time went onto the picture's; on core 2 (Vita, 28/12) the second hand still began late where lists are long */
static int put_later = 1;              /* --beside-later 0: the game waits for the picture whenever a thing leaves its groups, also one that only changes its looks (scar_groups_leave) */
static int seen_late;                  /* --beside-swap 1: the game waits for the swap, too, before it takes what is seen */
static int think_first = 1;            /* --beside-think 0: the people think once what is seen is known, not meanwhile */
static int cut_kind = 2;               /* --beside-cut: where the first hand stops, see cut_choose(): 0 after 004f7fa0, 1 before it, 4 before 004f4ca0, 2 what the last pictures say */
static int copies = 1;                 /* --beside-copies 0: the second hand's memory gets what the game wrote while both sides stand still, like the first's. Else that hand
                                          copies it itself, from the first's, while that one looks for what is seen (second_has_moved()) */
static int second_copies;
static int core2 = 2;                  /* --beside-core2: the second one's */
static uint8_t *own2;                  /* .. and its memory */
static uint8_t *own, *was;             /* the picture's memory; what it was given */
static int seeing;                     /* .. and what is seen isn't either */
static int waiting;                    /* a picture's part was started and its results are not given back yet */
static uint64_t jobs, given, both, gone, lost, lost_pages[HLE_RAM_SIZE >> 12];
static uint32_t stack_top;
static uint64_t late_time;
static double took[13], since;          /* the game between two pictures; its part of the picture; the picture; the copies */

int scar_beside_inside(void) { return hle_side(); }

int scar_beside_option(const char *name, const char *v)
{
    if (scar_ahead_option(name, v)) return 1;
    if (!strcmp(name, "--beside")) scar_beside = atoi(v);
    else if (!strcmp(name, "--beside-core")) core = atoi(v);
    else if (!strcmp(name, "--beside-help")) help = atoi(v);
    else if (!strcmp(name, "--beside-halves")) halves = atoi(v);
    else if (!strcmp(name, "--beside-seen")) seen_first = atoi(v);
    else if (!strcmp(name, "--beside-lists")) scar_beside_lists = atoi(v);
    else if (!strcmp(name, "--beside-core2")) core2 = atoi(v);
    else if (!strcmp(name, "--beside-think")) think_first = atoi(v);
    else if (!strcmp(name, "--beside-swap")) seen_late = atoi(v);
    else if (!strcmp(name, "--beside-cut")) cut_kind = atoi(v);
    else if (!strcmp(name, "--beside-copies")) copies = atoi(v);
    else if (!strcmp(name, "--beside-later")) put_later = atoi(v);
    else return 0;
    return 1;
}

static uint32_t renewed[HLE_RAM_SIZE >> 8];                   /* a bit for each 8 bytes: see renew() */
static int kept_apart(uint32_t a) { return a < 0x4000 || (a < stack_top && a >= stack_top - 0x10000); }
static int near_apart(uint32_t line) { return line < 0x4000 || (line < stack_top && line + 32 > stack_top - 0x10000); }      /* some of its words may be */

/* Which lines of 32 bytes were written, a byte for each block of 256 and a bit for each of its lines: a table for each side, less the host's address >> 8 of the memory it is for. The converted code marks them
   (tools/mark_stores.py), but for the stack's; the runtime does with HLE_NOTE */
#define BLOCKS (HLE_RAM_SIZE >> 8)
__attribute__((aligned(64))) uint8_t hle_marks_of[BLOCKS + 512], *hle_marks_at[3];
__attribute__((aligned(64))) static uint8_t own_marks_of[BLOCKS + 512], own2_marks_of[BLOCKS + 512];
#define WRITES (1 << 17)
#define BLOCK_OF(e) (256 * ((e) & 0xFFFFFF))      /* what stands in a list: the block, its lines << 24 */
#define LINES_OF(e) ((e) >> 24)
static uint32_t moved[2][BLOCKS];      /* what the picture's memory is given this time: before the game's part of the picture, and what that part changed */
static int n_moved[2];
typedef struct { uint32_t at, was, now; } Wrote;
enum { GAME, PICTURE, HELPER, HANDS };                         /* who works on a pile, see below */
#define SEEN_WRITES WRITES
static Wrote wrote_pic[2][WRITES], wrote_seen[2][SEEN_WRITES];      /* what the picture changed: found by its thread and by the helper; the same of the look at what is seen */
static Wrote wrote_swap[4096];         /* .. and the swap between the two, see swap_end() */
static Wrote *const wrote_at[3][2] = {{wrote_seen[0], wrote_seen[1]}, {wrote_pic[0], wrote_pic[1]}, {wrote_swap, NULL}};
static int writes_at[3][2], writes_most;
static int stage = 1;                  /* on the picture's side: 0 in the look at what is seen */
#define wrote_by wrote_at[1]
#define writes writes_at[1]
static uint64_t all_moved, all_late, all_marked;

#ifdef SCAR_TEST_HASH
static uint32_t missed_at[2][BLOCKS];                         /* SCAR_MARKS=1: is every block that changed marked? */
static int checks(void) { static int on = -1; if (on < 0) on = getenv("SCAR_MARKS") != NULL; return on; }
static void check(int side)
{
    if (side && own2 && checks()) for (uint32_t k = 0x40; k < BLOCKS; k++) if (memcmp(own2 + 256 * k, was + 256 * k, 256)) {
        int i = 0; while (own2[256 * k + i] == was[256 * k + i]) i++;
        if (!missed_at[1][k]++) fprintf(stderr, "UNMARKED 2 %07x at %llu\n", (unsigned)(256 * k + i), (unsigned long long)jobs);
    }
    const uint8_t *now = side ? own : hle_ram, *base = side ? was : own, *n = own_marks_of + 256;
    if (checks()) for (uint32_t k = 0x40; k < BLOCKS; k++) if (memcmp(now + 256 * k, base + 256 * k, 256)) {
        const uint32_t *a = (const uint32_t *)(now + 256 * k), *b = (const uint32_t *)(base + 256 * k);
        int i = 0; while (i < 64 && (a[i] == b[i] || (side && n[k] >> i / 8 & 1))) i++;
        if (i == 64) continue;
        if (!missed_at[side][k]++) fprintf(stderr, "UNMARKED %d %07x at %llu\n", side, (unsigned)(256 * k + 4 * i), (unsigned long long)jobs);
        if (!side) memcpy(own + 256 * k, now + 256 * k, 256), memcpy(was + 256 * k, now + 256 * k, 256);
    }
}
#else
#define check(side)
#endif

/* The blocks noted in a table, which is cleared */
static int noted_in(uint8_t *table, uint32_t *list, uint32_t from, uint32_t to)
{
    uint64_t *m = (uint64_t *)(table + 256);
    int n = 0;
    for (uint32_t g = from; g < to; g += 8) {
        if (g + 64 < BLOCKS / 8) ahead(m + g + 64), ahead(m + g + 68);
#ifdef __ARM_NEON
        const uint64x2_t a = vorrq_u64(vorrq_u64(vld1q_u64(m + g), vld1q_u64(m + g + 2)), vorrq_u64(vld1q_u64(m + g + 4), vld1q_u64(m + g + 6)));
        if (!vget_lane_u64(vorr_u64(vget_low_u64(a), vget_high_u64(a)), 0)) continue;
#else
        if (!(m[g] | m[g + 1] | m[g + 2] | m[g + 3] | m[g + 4] | m[g + 5] | m[g + 6] | m[g + 7])) continue;
#endif
        for (uint32_t q = g; q < g + 8; q++) if (m[q]) {
            const uint64_t v = m[q];
            m[q] = 0;
            for (uint32_t k = 0; k < 8; k++) if (v >> 8 * k & 255) list[n++] = (8 * q + k) | (uint32_t)(v >> 8 * k & 255) << 24;
        }
    }
    return n;
}
static int noted(uint8_t *table, uint32_t *list) { return noted_in(table, list, 0, BLOCKS / 8); }
static inline int same_line(const uint8_t *a, const uint8_t *b)
{
    const uint64_t *p = (const uint64_t *)(const void *)a, *q = (const uint64_t *)(const void *)b;
    return !((p[0] ^ q[0]) | (p[1] ^ q[1]) | (p[2] ^ q[2]) | (p[3] ^ q[3]));
}
#define EACH_LINE(at, lines, a) for (uint32_t l_ = (lines), a; l_ && ((a) = (at) + 32 * (uint32_t)__builtin_ctz(l_), 1); l_ &= l_ - 1)
static int find_in(uint32_t e, Wrote *to, int n, int room)
{
    EACH_LINE(BLOCK_OF(e), LINES_OF(e), at) {
        const uint32_t *o = (const uint32_t *)(own + at);
        uint32_t *w = (uint32_t *)(was + at);
        const int apart = near_apart(at);
        for (int i = 0; i < 8; i++) if (o[i] != w[i]) {
            if (!apart || !kept_apart(at + 4 * i)) {
                if (n == room) hle_die(NULL, "the picture changes too much");
                to[n].at = at + 4 * i; to[n].was = w[i]; to[n++].now = o[i];
            }
            w[i] = o[i];
        }
    }
    return n;
}
#ifdef SCAR_TEST_HASH
static int tell_order(void) { static int on; if (!on) on = getenv("SCAR_ORDER") ? 1 : 2; return on == 1; }
static int tell_lost(void) { static int on; if (!on) on = getenv("SCAR_LOST") ? 1 : 2; return on == 1; }
#endif
/* A word that both sides changed, and one of them down: places in memory, not a count. The list of what a ray hits (0081faf0) is used by both sides in the same frame: with
   two hits before, one less here and two less there added up to an end before its beginning, and the next to look through it (004dcd90) went round four thousand million
   times. Rare: once in eleven long games on the PC, frozen for as long as that takes */
static inline int is_place(uint32_t v) { return !(v & 3) && v >= 0x100000u && v < HLE_RAM_SIZE; }
static inline int are_places(uint32_t was_, uint32_t a, uint32_t b) { return (a < was_ || b < was_) && is_place(was_) && is_place(a) && is_place(b); }
/* --beside-halves: what the two hands changed becomes one again in both memories and in was. e: the block and the lines that the first hand noted; other: those of
   the second. A word that both changed: the second half comes later in the frame, so its value stays; of a count, both differences do. What the first half leaves in the
   places in alone[] is only about its own drawing (the list being built, the state of the device): the second hand's stands, changed or not */
static const uint32_t alone[][2] = {{0, 0x4000}, {0x807000, 0x80ACB0}, {0x80ACB8, 0x80C000}, {0x828000, 0x829000}, {0x830000, 0x830100}, {0x830130, 0x833A20}, {0x8345C0, 0x835C80}, {0x835D00, 0x836000}, {0x860000, 0x863000}, {0xDAF000, 0xDB5000}};
static int both_end;                   /* the first hand came to the cut: else it made the whole picture, and the second's work is dropped */
static uint32_t clash_pages[BLOCKS >> 4];
static uint64_t clashes[HANDS];
static int is_alone(uint32_t a) { for (unsigned k = 0; k < sizeof alone / sizeof *alone; k++) if (a >= alone[k][0] && a < alone[k][1]) return 1; return 0; }
static int near_alone(uint32_t line) { return line < 0x863000 || (line >= 0xDAF000 && line < 0xDB5000); }      /* it may be in alone[] */
static int find_both(uint32_t e, uint32_t other, Wrote *to, int n, uint64_t *clash)
{
    EACH_LINE(BLOCK_OF(e), LINES_OF(e) | other, at) {
        const uint32_t bit = at >> 5 & 7, flags = (LINES_OF(e) >> bit & 1) | (other >> bit & 1) << 1 | (both_end ? 0 : 4);
        uint32_t *const x = (uint32_t *)(own + at), *const y = (uint32_t *)(own2 + at), *const w = (uint32_t *)(was + at);
        if ((flags == 2 || (flags == 1 && !near_alone(at))) && !near_apart(at)) {      /* nearly all: one hand wrote there, so its value stays */
            const uint32_t *const from = flags == 1 ? x : y;
            uint32_t *const to_ = flags == 1 ? y : x;
            if (n > WRITES - 8) hle_die(NULL, "the picture changes too much");
            for (int i = 0; i < 8; i++) {
                const uint32_t o = w[i], v = from[i];
                if (v == o) continue;
                w[i] = to_[i] = v;
                to[n].at = at + 4 * i; to[n].was = o; to[n++].now = v;
            }
            continue;
        }
        for (int i = 0; i < 8; i++) {
            const uint32_t a = at + 4 * i, o = w[i], p = flags & 1 ? x[i] : o, q = flags & 2 ? y[i] : o;      /* (what a hand did not write is as it was) */
            uint32_t v;
            if (p == o && q == o) continue;
            if (flags & 4) v = p;
            else if (p == o || p == q || is_alone(a)) v = q;
            else if (a >= 0x830100 && a < 0x830130) v = p + q - o;    /* how much was drawn */
            else if (q == o) v = p;
            else {
                const int32_t up = (int32_t)(p - o), more_ = (int32_t)(q - o);
                v = up >= -64 && up <= 64 && more_ >= -64 && more_ <= 64 && !are_places(o, p, q) ? q + (uint32_t)up : q;
                if (!kept_apart(a)) {
                    ++*clash; clash_pages[a >> 12]++;
#ifdef SCAR_TEST_HASH
                    if (tell_lost()) fprintf(stderr, "CLASH %llu %07x was %08x first %08x second %08x\n", (unsigned long long)jobs, (unsigned)a, (unsigned)o, (unsigned)p, (unsigned)q);
#endif
                }
            }
            x[i] = y[i] = w[i] = v;
            if (v == o || kept_apart(a)) continue;
            if (n == WRITES) hle_die(NULL, "the picture changes too much");
            to[n].at = a; to[n].was = o; to[n++].now = v;
        }
    }
    return n;
}
/* To the picture: what the game has written since the last time. (What the picture itself wrote is the same on both sides once its results are taken; where the game
   kept its own, the block is noted.) A third of the noted lines are as they were: those are not written. Reading in so many places waits for the memory
   most of the time, so all the threads that are free do it, and the most of it while the game does its part of the picture. What that part writes meanwhile is noted
   again, and copied when it is done */
static void copy_in(uint32_t e)
{
    EACH_LINE(BLOCK_OF(e), LINES_OF(e), at) {
        const uint8_t *const from = hle_ram_of[0] + at;
        if (same_line(own + at, from)) continue;
        memcpy(own + at, from, 32);
        memcpy(was + at, from, 32);
        if (own2 && !second_copies) memcpy(own2 + at, from, 32);
    }
}
/* A pile of blocks to copy (or to look through for what the picture changed: find 1, 2 with two hands, 3 after the look at what is seen; or what it changed to give back: 4; or a table of marks to read: 5), taken 32 at a time by whoever is there: the thread that needs it, and a helper on the
   core that gives the lists to the GPU, which is idle for most of a frame. If the helper comes late the others have done it all. at: the pile's number << 16 | the
   next handful. One who comes with the number of a pile that is over takes nothing */
#define HANDFUL 32
#define PARTS 8                        /* of a table of marks (find 5) */
#define UNIT 16                        /* words to give back (find 4) that count as one of the pile */
static uint8_t *part_table;
static uint32_t part_list[PARTS][BLOCKS / PARTS];
static int part_n[PARTS], give_stage, give_n;
static uint8_t second_lines[BLOCKS];  /* beside a list of blocks (find 2): the lines that the second hand noted */
static void take_words(int at, int from, int to);
static struct { const uint32_t *list; int n, find; uint32_t at, left; } pile;
static uint32_t piles;
static void pile_up(const uint32_t *list, int n, int find)
{
    const uint32_t no = ++piles << 16;
    __atomic_store_n(&pile.at, no | 0xFFFF, __ATOMIC_SEQ_CST);
    pile.list = list; pile.n = n; pile.find = find;
    __atomic_store_n(&pile.left, (uint32_t)(n + HANDFUL - 1) / HANDFUL, __ATOMIC_SEQ_CST);
    __atomic_store_n(&pile.at, no, __ATOMIC_SEQ_CST);
}
static void pile_work(uint32_t no, int hand)
{
    uint32_t v = __atomic_load_n(&pile.at, __ATOMIC_SEQ_CST);
    for (;;) {
        const uint32_t *list = pile.list;
        const int n = pile.n, find = pile.find, from = (int)(v & 0xFFFF) * HANDFUL, to = from + HANDFUL < n ? from + HANDFUL : n;
        if ((v ^ no << 16) >> 16 || from >= n) return;
        if (!__atomic_compare_exchange_n(&pile.at, &v, v + 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) continue;
        if (find == 5) { const int p = from / HANDFUL; part_n[p] = noted_in(part_table, part_list[p], p * (BLOCKS / 8 / PARTS), (p + 1) * (BLOCKS / 8 / PARTS)); }
        else if (find == 4) take_words(give_stage, from * UNIT, to * UNIT < give_n ? to * UNIT : give_n);
        else for (int k = from; k < to; k++) {
            if (k + 4 < to) {
                const uint32_t e = list[k + 4], other = find == 2 ? second_lines[k + 4] : 0;
                EACH_LINE(BLOCK_OF(e), LINES_OF(e), at) ahead(own + at), ahead((find ? was : hle_ram_of[0]) + at);
                if (!find) {                                  /* and where it goes: two lines in three are written */
                    const uint32_t f = list[k + 3];
                    EACH_LINE(BLOCK_OF(f), LINES_OF(f), at) { ahead(was + at); if (own2 && !second_copies) ahead(own2 + at); }
                }
                EACH_LINE(BLOCK_OF(e), other, at) { ahead(own2 + at); if (!(LINES_OF(e) >> (at >> 5 & 7) & 1)) ahead(was + at); }
            }
            if (find == 2) writes[hand - PICTURE] = find_both(list[k], second_lines[k], wrote_by[hand - PICTURE], writes[hand - PICTURE], &clashes[hand]);
            else if (find) { const int h = hand - PICTURE, at = find == 1; writes_at[at][h] = find_in(list[k], wrote_at[at][h], writes_at[at][h], at ? WRITES : SEEN_WRITES); }
            else copy_in(list[k]);
        }
        __atomic_fetch_sub(&pile.left, 1, __ATOMIC_SEQ_CST);
        v = __atomic_load_n(&pile.at, __ATOMIC_SEQ_CST);
    }
}
static void ends_out(void)             /* the scratchpad and the frames of the functions that wait for this one: always */
{
    for (uint32_t b = 0; b < 0x40; b++) copy_in(b | 0xFF000000u);
    for (uint32_t b = stack_top >> 8; b < STACK_END >> 8; b++) copy_in(b | 0xFF000000u);
    if (!own2) return;                 /* (its own, for the stack is not noted) */
    for (uint32_t a = 0; a < 0x4000; a += 32) if (!same_line(own2 + a, own + a)) memcpy(own2 + a, own + a, 32);
    for (uint32_t a = stack_top & ~255u; a < STACK_END; a += 32) if (!same_line(own2 + a, own + a)) memcpy(own2 + a, own + a, 32);
}

/* The picture's thread. Its side of what the runtime keeps for each (hle_side()): the clock goes on from the game's, and its time, the bits it changed in the
   interrupt registers and what became due meanwhile are the game's when the results are taken */
#ifdef __vita__
typedef SceUID Sem;
static int sem_up(Sem *s, const char *name) { *s = sceKernelCreateSema(name, 0, 0, 1000, NULL); return *s >= 0; }
static void down(Sem *s) { while (sceKernelWaitSema(*s, 1, NULL) < 0) sceKernelDelayThread(100); }
static void up(Sem *s) { sceKernelSignalSema(*s, 1); }
static void rest(void) { sceKernelDelayThread(20); }
void scar_beside_rest(void) { rest(); }
static uint32_t floats;                /* how the game's thread rounds: each thread has its own */
static void floats_of_game(void) { __asm__ volatile("vmrs %0, fpscr" : "=r"(floats)); }
static void floats_here(void) { __asm__ volatile("vmsr fpscr, %0" : : "r"(floats)); }
static void *room(size_t n)            /* apart from the C library's heap, which has 56 MB left at most */
{
    void *p = NULL;
    const SceUID b = sceKernelAllocMemBlock("scar_beside", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, (n + 0xFFFF) & ~0xFFFFu, NULL);
    if (b < 0 || sceKernelGetMemBlockBase(b, &p) < 0) { LOG("BESIDE: no memory, %u KB (%08x)\n", (unsigned)(n >> 10), (unsigned)b); return NULL; }
    return p;
}
#else
typedef sem_t Sem;
static int sem_up(Sem *s, const char *name) { (void)name; return !sem_init(s, 0, 0); }
static void down(Sem *s) { while (sem_wait(s)) {} }
static void up(Sem *s) { sem_post(s); }
static void rest(void) { sched_yield(); }
void scar_beside_rest(void) { rest(); }
static fenv_t floats;
static void floats_of_game(void) { fegetenv(&floats); }
static void floats_here(void) { fesetenv(&floats); }
static void *room(size_t n) { return aligned_alloc(4096, n); }
#endif
static Sem go, done, more, go2, done2, seen_done, complete;
static void helper_thread(void) { for (uint32_t no = 1;; no++) { down(&more); pile_work(no, HELPER); } }
static void pile_new(const uint32_t *list, int n, int find) { pile_up(list, n, find); if (help) up(&more); }
static void pile_done(void) { for (int k = 0; __atomic_load_n(&pile.left, __ATOMIC_SEQ_CST); k++) if (k > 5000) rest(); }      /* what another thread has begun: soon */
static uint32_t seen_list[2 * BLOCKS], seconds_list[BLOCKS];
static int seen_n, seconds_n;          /* the blocks of the look at what is seen, for the second hand's memory; the blocks that hand wrote */
static void find_seen(uint32_t no)      /* after the look at what is seen */
{
    seen_n = noted(own_marks_of, seen_list);
    writes_at[0][0] = writes_at[0][1] = 0;
    pile_new(seen_list, seen_n, 3);
    pile_work(no, PICTURE);
    pile_done();
}
static void second_has_seen(void)      /* from was: the first hand is at work in own already, and was does not change before both are done */
{
    for (int k = 0; k < seen_n; k++) {
        if (k + 4 < seen_n) EACH_LINE(BLOCK_OF(seen_list[k + 4]), LINES_OF(seen_list[k + 4]), a) ahead(own2 + a), ahead(was + a);
        EACH_LINE(BLOCK_OF(seen_list[k]), LINES_OF(seen_list[k]), a) if (!same_line(own2 + a, was + a)) memcpy(own2 + a, was + a, 32);
    }
    seen_n = 0;
}
static void second_has_moved(void)     /* .. and before that what the game wrote. What the look at what is seen writes to was meanwhile is in seen_list: that comes again */
{
    const uint32_t *const list = moved[0];
    const int n = n_moved[0];
    for (int k = 0; k < n; k++) {
        if (k + 4 < n) EACH_LINE(BLOCK_OF(list[k + 4]), LINES_OF(list[k + 4]), a) ahead(own2 + a), ahead(was + a);
        EACH_LINE(BLOCK_OF(list[k]), LINES_OF(list[k]), a) if (!same_line(own2 + a, was + a)) memcpy(own2 + a, was + a, 32);
    }
}
static int find_writes(void)           /* on the picture's side. Afterwards was is what own is again */
{
    static uint32_t list[BLOCKS];
    int n = noted(own_marks_of, list);
    writes[0] = writes[1] = 0;
    if (own2) {
        const uint32_t *const other = seconds_list;
        static uint8_t in[BLOCKS];
        const int m = seconds_n, first = n;
        for (int k = 0; k < m; k++) in[other[k] & 0xFFFFFF] = (uint8_t)LINES_OF(other[k]);
        for (int k = 0; k < first; k++) { const uint32_t b = list[k] & 0xFFFFFF; second_lines[k] = in[b]; in[b] = 0; }
        for (int k = 0; k < m; k++) { const uint32_t b = other[k] & 0xFFFFFF; if (in[b]) { in[b] = 0; second_lines[n] = (uint8_t)LINES_OF(other[k]); list[n++] = b; } }
    }
    all_marked += n;
    pile_new(list, n, own2 ? 2 : 1);
    return n;
}
#define CALL(k, at, a0, a1) ((k)->r[4].d[0] = (uint64_t)(int64_t)(int32_t)(a0), (k)->r[5].d[0] = (uint64_t)(int64_t)(int32_t)(a1), rc_dispatch(k, at))
static uint32_t word(uint32_t a) { uint32_t v; memcpy(&v, hle_ram + (a & (HLE_RAM_SIZE - 1)), 4); return v; }
static int place(uint32_t v) { return v >= 0x100000 && v < HLE_RAM_SIZE && !(v & 3); }
static uint32_t bits(uint32_t game, uint32_t was_, uint32_t now) { const uint32_t d = was_ ^ now; return (game & ~d) | (now & d); }
static HleThread pic_thread;            /* as if a thread of the game's ran it */
#define pic pic_thread.c
void scar_beside_gs(int side);         /* pack_main.c: whose register the GS sets */
static uint32_t pic_frame;
static struct { uint64_t vtime; uint32_t intc, dmac, csr; } then, split;
/* 004f2810(?, frame, kind) makes a picture: what is seen, some of the game's own bookkeeping, the drawing. Each side runs that very function, and the hooks below leave
   out the calls in it that are another side's (kept_from()). The game's: the clock of the picture's animations, the list of things to add and take away (004f2e20),
   the marks and the sprites (0044e210, 003ba830), and what is seen (004ecf40) without --beside-seen. The picture's: the swap and the start of the frame (004fc7d0),
   the drawing (004ece00) and the frame's end (004fc7a0), and what is seen with --beside-seen */
enum { WHOLE, OF_GAME, OF_PICTURE, OF_SECOND };
static int part_of[3];
static R5900Ctx pic_from;              /* the picture's registers as that function began */
static uint32_t pic_clock;             /* the clock after the game's part: the picture's run of the function would move it again */
#define CLOCK_AT(c) RAM((c)->r[28].w[0] - 17192)
void GUEST_FN(scar_beside_picture)(R5900Ctx *c);
static void part(R5900Ctx *c, int which)
{
    const int side = hle_side();
    part_of[side] = which;
    if (which != OF_GAME) c->r[6].d[0] = 128;                 /* its third way to be called: without the step that counts the time (006cb9a0) */
    GUEST_FN(scar_beside_picture)(c);
    part_of[side] = WHOLE;
}

/* --beside-halves 1: the picture by two threads. 004f5c00 draws the world in 166 steps; before its call of 004f7d40 (after the people) lies half of the work, and the steps after it
   need nearly nothing of what the ones before leave (docs/DIAGNOSTICO.md). The first hand does the swap and the start of the frame, then the picture up to there, and
   stops. The second starts with a memory of its own just like the first's, goes the same way but for the steps that draw (GROUP), and does the rest */
static HleThread second_thread;
#ifdef SCAR_TEST_HASH
/* The CPU's model (tools: qemu and its plugin) sees these by their addresses: where the parts of a picture begin on each side, for what waits for what */
#define PHASE(k) __attribute__((noinline)) void scar_phase_##k(void) { __asm__ volatile("nop"); }
PHASE(0) PHASE(1) PHASE(2) PHASE(3) PHASE(4) PHASE(5) PHASE(6) PHASE(7) PHASE(8) PHASE(9)
#define phase(k) scar_phase_##k()
#else
#define phase(k) ((void)0)
#endif
static uint32_t entry[3];              /* the stack where 004f5c00 began; 0: not yet, 1: the cut is behind */
static uint32_t scene[3];              /* the same, and it stays */
static int late_next[3];               /* 004f7d40 is behind: the next 004f4ca0 is the late cut (the scene asks for it before, too) */
static jmp_buf cut;
static uint64_t whole, cuts[3];        /* pictures without a cut; by the place of the cut */
static double second_took, step_now[2], step_from;   /* seconds: the second hand, from when it was told to begin; 004f7fa0 and the steps from 004f7d40 to 004f4ca0, by whoever did
                                          them in this picture; when those began */
static void cut_choose(void), cut_learn(double first, double second);
static void early_end(void);
static void second_part(void)
{
    entry[2] = 0;
    part(&second_thread.c, OF_SECOND);
}
static double second_told;
static __attribute__((noinline)) void second_thread_runs(void)
{
    floats_here();
    up(&done2);
    for (;;) {
        down(&go2);
        double t = hle_host_seconds();
        phase(7);
        if (second_copies) {                                  /* once when the copies for the first are done, and again when it has seen */
            scar_draw_complete();                             /* (what is seen draws nothing: the last picture's list is still) */
            up(&complete);
            t = hle_host_seconds();
            second_has_moved();
            took[11] += hle_host_seconds() - t;
            down(&go2);
            t = hle_host_seconds();
        }
        took[10] += t - second_told;
        second_has_seen(); second_part(); seconds_n = noted(own2_marks_of, seconds_list); phase(8); took[9] += hle_host_seconds() - t; second_took = hle_host_seconds() - second_told; up(&done2);
    }
}
#ifdef SCAR_TEST_HASH
/* SCAR_PAIR=n: every n-th picture is also made by one hand alone, in a process of its own that starts from the same memory: its list and memory are the truth for that
   picture. Serial (--beside 1) only: a fork has the one thread */
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
void scar_draw_pair(const char *to);
#define BLOCK_AT 0x580000u
#define BLOCK (1536u << 10)              /* (512 KB of it was too little: the people of the mansion's garden and the scenes before it filled the first hand's half on the Vita, and
                                           the game ended on something it had not got) */
static uint8_t *truth;
static int paired;
static uint32_t *wrongs;
void GUEST_FN(scar_beside_picture)(R5900Ctx *c);
static int pair_due(void)
{
    static int n = -1;
    if (n < 0) { const char *e = getenv("SCAR_PAIR"); n = e ? atoi(e) : 0; }
    return n && scar_beside == 1 && jobs && jobs % (uint64_t)n == 0 && (!getenv("SCAR_PAIR_FROM") || hle_frame >= (uint64_t)atoll(getenv("SCAR_PAIR_FROM")));
}
static void pair_whole(const R5900Ctx *k)                     /* --beside-seen: the truth is the function as it was, by the game's thread */
{
    paired = 0;
    if (!pair_due()) return;
    fflush(NULL);
    const pid_t kid = fork();
    if (!kid) {
        R5900Ctx c = *k;
        own2 = NULL; scar_beside = 0; seen_first = 0;
        GUEST_FN(scar_beside_picture)(&c);
        scar_draw_pair(getenv("SCAR_PAIR0"));
        _exit(0);
    }
    int st = 0;
    paired = !(kid < 0 || waitpid(kid, &st, 0) < 0 || st);
    if (!paired) fprintf(stderr, "PAIR: the other process failed (%d) at %llu\n", st, (unsigned long long)jobs);
}
void GUEST_FN(scar_at_004ece00)(R5900Ctx *c);
static void pair_of(R5900Ctx *c)
{
    if (seen_first) return;
    static int n = -1;
    if (n < 0) { const char *e = getenv("SCAR_PAIR"); n = e ? atoi(e) : 0; }
    paired = n && scar_beside == 1 && jobs % (uint64_t)n == 0 && (!getenv("SCAR_PAIR_FROM") || hle_frame >= (uint64_t)atoll(getenv("SCAR_PAIR_FROM")));
    if (!paired) return;
    if (!truth) { truth = mmap(NULL, HLE_RAM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0); wrongs = calloc(HLE_RAM_SIZE / 4, 4); }
    fflush(NULL);
    const pid_t kid = fork();
    if (!kid) {
        own2 = NULL;
        entry[1] = 0;
        GUEST_FN(scar_at_004ece00)(c);
        CALL(c, 0x4FC7A0, 0, 0);
        scar_draw_pair(getenv("SCAR_PAIR0"));
        memcpy(truth, own, HLE_RAM_SIZE);
        _exit(0);
    }
    int st = 0;
    if (kid < 0 || waitpid(kid, &st, 0) < 0 || st) { fprintf(stderr, "PAIR: the other process failed (%d) at %llu\n", st, (unsigned long long)jobs); paired = 0; }
}
static void pair_seen(void)                                   /* the halves' memory, put together, against it */
{
    if (!paired || seen_first) return;
    for (uint32_t a = 0x4000; a < HLE_RAM_SIZE; a += 4) if (memcmp(own + a, truth + a, 4) && !(a >= BLOCK_AT && a < BLOCK_AT + BLOCK) && !(a >= (stack_top & ~3u) - 0x2000 && a < STACK_END)) {
        if (!wrongs[a >> 2]++) { uint32_t x, y; memcpy(&x, truth + a, 4); memcpy(&y, own + a, 4); if (!(x >= BLOCK_AT && x < BLOCK_AT + BLOCK)) fprintf(stderr, "WRONG %07x at %llu: %08x, one hand %08x\n", (unsigned)a, (unsigned long long)jobs, (unsigned)y, (unsigned)x); }
    }
}
#endif
/* The GS's memory, as the game keeps it: 0xDB1784 has for each of its parts the texture that lies there, and each texture says at +72 which of its places it is in (-1:
   none). The table left is the second hand's (alone[]), so what the first hand's textures say goes back to what it was. Else a texture is in the table and says it is
   not; it is deleted without leaving the table, and later the game clears "its" part of the table by whatever lies in that memory by then */
#define GS_TABLE 0xDB1784u
#define GS_PARTS 256
static void textures_as_they_were(void)
{
    for (int of = 0; of < 2; of++) for (uint32_t k = 0; k < GS_PARTS; k++) {
        uint32_t t, kind[2], state;
        memcpy(&t, (of ? was : own) + GS_TABLE + 4 * k, 4);
        if (!place(t) || t > HLE_RAM_SIZE - 256) continue;
        memcpy(&kind[0], own + t, 4); memcpy(&kind[1], was + t, 4);
        memcpy(&state, was + t + 72, 4);
        if (kind[0] != kind[1]) state = ~0u;                  /* made in this very half */
        memcpy(own + t + 72, &state, 4);
    }
}
static double first_began, first_took;
static void halves_begin(R5900Ctx *c)                         /* before 004ece00 */
{
#ifdef SCAR_TEST_HASH
    pair_of(c);
#endif
    static uint32_t list[BLOCKS];
    const int n = seen_first ? 0 : noted(own_marks_of, list);
    for (int k = 0; k < n; k++) {                             /* what that changed: to the other memory too; the blocks stay noted */
        own_marks_of[256 + (list[k] & 0xFFFFFF)] = (uint8_t)LINES_OF(list[k]);
        EACH_LINE(BLOCK_OF(list[k]), LINES_OF(list[k]), a) if (!same_line(own2 + a, own + a)) memcpy(own2 + a, own + a, 32);
    }
    second_thread = pic_thread;
    second_thread.c = pic_from;
    second_thread.c.ram = own2; second_thread.c.marks = hle_marks_at[2]; second_thread.c.backedges = &hle_backedge_of[2]; second_thread.c.near = rc_near_of[2];
    memcpy(rt_vu0_mem_of[2], rt_vu0_mem_of[1], 4096); rt_vu0_itop_of[2] = rt_vu0_itop_of[1];
    hle_frame_of[2] = hle_frame_of[1];
    hle_vtime_of[2] = hle_vtime_of[1];
    split.intc = hle_intc_stat_of[2] = hle_intc_stat_of[1];
    split.dmac = hle_dmac_stat_of[2] = hle_dmac_stat_of[1];
    split.csr = hle_gs_csr_of[2] = hle_gs_csr_of[1];
    scar_draw_left(0);
    entry[1] = 0;
    cut_choose();
    step_now[0] = step_now[1] = 0;
    second_told = first_began = hle_host_seconds();
    if (scar_beside == 2) up(&go2);
    both_end = 1;
}
static void halves_end(void)                                  /* after 004fc7a0, or where that would have been */
{
    double t = hle_host_seconds();
    first_took = t - first_began;
    took[6] += first_took;
    phase(5);
    if (scar_beside != 2) { second_told = hle_host_seconds(); up(&go2); }
    down(&done2);
    phase(6);
    took[7] += hle_host_seconds() - t;
    early_end();
    cut_learn(1e3 * first_took, 1e3 * second_took);
    if (!both_end) return;
    textures_as_they_were();
    scar_draw_join();
#ifdef SCAR_TEST_HASH
    if (paired) scar_draw_pair(getenv("SCAR_PAIR1"));
#endif
    hle_vtime_of[1] += hle_vtime_of[2] - split.vtime;
    hle_intc_stat_of[1] = bits(hle_intc_stat_of[1], split.intc, hle_intc_stat_of[2]);
    hle_dmac_stat_of[1] = bits(hle_dmac_stat_of[1], split.dmac, hle_dmac_stat_of[2]);
    hle_gs_csr_of[1] = bits(hle_gs_csr_of[1], split.csr, hle_gs_csr_of[2]);
}
/* 004f5c00(the scene, ..) */
void GUEST_FN(scar_beside_world)(R5900Ctx *c);
HLE_FN(scar_beside_world)
{
    const int side = hle_side(), first = own2 && side && !entry[side];
    if (first) {
        entry[side] = scene[side] = c->r[29].w[0];
        late_next[side] = 0;                                  /* a hand that was cut at 004f7d40 left it set: the next late cut came far too early, and most of that picture was missing */
    }
    GUEST_FN(scar_beside_world)(c);
    if (first) entry[side] = 1;
}
/* The step before 004f7d40, 004f7fa0, is a quarter of the first hand's work where there are streets, and little of it in a house. The ones from there to 004f4ca0 are a
   tenth of the second's, which has more to do than the first in a crowd. So there are three places for the cut, and each picture takes the one that would have left
   the two hands most alike in the last ones */
enum { MIDDLE, EARLY, LATE };
static int cut_at;                     /* this picture's: before 004f7d40, 004f7fa0, 004f4ca0 */
static double steps_ms[2], first_ms, second_ms;      /* 004f7fa0; from 004f7d40 to 004f4ca0; the hands as if the cut were in the middle. Smoothed */
static double longest(int at)
{
    const double f = first_ms + (at == LATE ? steps_ms[1] : at == EARLY ? -steps_ms[0] : 0), s = second_ms + (at == LATE ? -steps_ms[1] : at == EARLY ? steps_ms[0] : 0);
    return f > s ? f : s;
}
static void cut_choose(void)
{
#ifdef SCAR_TEST_HASH
    if (cut_kind == 3) { static uint32_t n; cut_at = n++ * 2 / 3 % 3; return; }  /* (tests: all places, whatever the times say) */
#endif
    if (cut_kind != 2) { cut_at = cut_kind == 4 ? LATE : cut_kind == 1 ? EARLY : MIDDLE; return; }
    int best = cut_at;
    for (int k = MIDDLE; k <= LATE; k++) if (longest(k) < longest(best)) best = k;
    if (longest(best) < longest(cut_at) - 0.3) cut_at = best;
}
static void cut_learn(double first, double second)           /* ms of this picture's hands, from the same moment */
{
    if (!both_end) return;
    const double step[2] = {1e3 * step_now[0], 1e3 * step_now[1]}, k = 0.2;
    if (cut_at == EARLY) { first += step[0]; second -= step[0]; }
    if (cut_at == LATE) { first -= step[1]; second += step[1]; }
    for (int i = 0; i < 2; i++) steps_ms[i] += k * (step[i] - steps_ms[i]);
    first_ms += k * (first - first_ms); second_ms += k * (second - second_ms);
    cuts[cut_at]++;
}
static void cut_here(R5900Ctx *c)
{
    const int side = hle_side();
    if (side && entry[side] > 1 && c->r[29].w[0] == entry[side] - 192) {
        entry[side] = 1;
        if (side == 1) longjmp(cut, 1);
        scar_draw_half_b(1);
#ifdef SCAR_TEST_HASH
        if (scar_beside == 1 && getenv("SCAR_CLOCK")) hle_vtime_of[2] = hle_vtime_of[1];     /* as if one hand had done it all: the game's idea of the frame rate depends on it */
#endif
        split.vtime = hle_vtime_of[2];     /* (the way here is in the first hand's time already) */
    }
}
void GUEST_FN(scar_beside_cut)(R5900Ctx *c);
static int before(void) { return hle_side() == 2 && entry[2] > 1; }                       /* what comes before the cut: not the second hand's to draw */
static int of_scene(const R5900Ctx *c) { const int side = hle_side(); return side && entry[side] && c->r[29].w[0] == scene[side] - 192; }
HLE_FN(scar_beside_cut)                                       /* 004f7d40 */
{
    const int its = of_scene(c);
    if (its) late_next[hle_side()] = 1;
    if (cut_at != LATE) cut_here(c);
    if (before()) return;
    if (its) step_from = hle_host_seconds();
    GUEST_FN(scar_beside_cut)(c);
}
void GUEST_FN(scar_cut_004f4ca0)(R5900Ctx *c);
HLE_FN(scar_cut_004f4ca0)
{
    if (of_scene(c) && late_next[hle_side()]) {
        late_next[hle_side()] = 0;
        if (step_from > 0 && !before()) { step_now[1] = hle_host_seconds() - step_from; step_from = 0; }
        if (cut_at == LATE) cut_here(c);
    }
    GUEST_FN(scar_cut_004f4ca0)(c);
}
void GUEST_FN(scar_group_004f7fa0)(R5900Ctx *c);
HLE_FN(scar_group_004f7fa0)
{
    const int side = hle_side(), mine = side && c->r[29].w[0] == entry[side] - 192;
    if (mine && side == 1) scar_draw_lit_before(0);
    if (cut_at == EARLY) cut_here(c);
    if (side == 2 && entry[2] > 1) return;
    if (mine && side == 2) scar_draw_lit_before_b(1);
    const double t = hle_host_seconds();
    GUEST_FN(scar_group_004f7fa0)(c);
    if (mine) step_now[0] = hle_host_seconds() - t;
}
/* the steps before the cut that draw things: not the second hand's */
#define GROUP(name) void GUEST_FN(name)(R5900Ctx *c); HLE_FN(name) { if (hle_side() == 2 && entry[2] > 1) return; GUEST_FN(name)(c); }
GROUP(scar_group_004f90f0) GROUP(scar_group_004f6b10) GROUP(scar_group_004f6cd0) GROUP(scar_group_004fad80) GROUP(scar_group_004f7de0) GROUP(scar_group_004fa120)
GROUP(scar_group_004f6d20) GROUP(scar_group_004f6f70) GROUP(scar_group_004f7ed0) GROUP(scar_group_004fa730) GROUP(scar_group_004fa540) GROUP(scar_group_004f7060)
GROUP(scar_group_004f99e0) GROUP(scar_group_004f6c30) GROUP(scar_group_004f8080) GROUP(scar_group_004f70b0)
GROUP(scar_group_004fa340) GROUP(scar_group_004f9b20) GROUP(scar_group_004f8f90) GROUP(scar_group_004f9ad0) GROUP(scar_group_004f6a40)
GROUP(scar_group_004f7010) GROUP(scar_group_004f7ae0) GROUP(scar_group_004f7c60) GROUP(scar_group_004fa8b0)
GROUP(scar_group_004fa4e0) GROUP(scar_group_004f9900) GROUP(scar_group_004fa7c0) GROUP(scar_group_004fad90)
/* three of them, lists of things that each choose their lights before they are drawn (006ab580): the last one's lights stay on for what follows. The second hand goes
   through them with the last thing alone in the list, and does not draw it */
static int lights_only;
static void lit_list(R5900Ctx *c, uint32_t at, void (*its)(R5900Ctx *))
{
    uint8_t *const head = c->ram + RAM(word(ARG(0) + 48) + at);
    uint32_t first, last;
    memcpy(&first, head, 4);
    if (!(last = first)) return;
    for (int k = 0; k < 100000; k++) { const uint32_t n = word(last); if (!n) break; last = n; }
    memcpy(head, &last, 4);
    lights_only = 1;
    its(c);
    lights_only = 0;
    memcpy(head, &first, 4);
}
#define LIT(name, at) void GUEST_FN(name)(R5900Ctx *c); HLE_FN(name) { if (hle_side() == 2 && entry[2] > 1) lit_list(c, at, GUEST_FN(name)); else GUEST_FN(name)(c); }
LIT(scar_group_004f72c0, 804) LIT(scar_group_004f7710, 828) LIT(scar_group_004f7960, 984)
void GUEST_FN(scar_group_006ab580)(R5900Ctx *c);
HLE_FN(scar_group_006ab580) { if (!lights_only || hle_side() != 2) GUEST_FN(scar_group_006ab580)(c); }

/* the calls of 004f2810 that not every side makes */
static int kept_from(void) { return part_of[hle_side()]; }
static void seen_end(void), swap_end(void);
void GUEST_FN(scar_part_004ecf40)(R5900Ctx *c);
HLE_FN(scar_part_004ecf40)                                    /* what is seen */
{
    const int p = kept_from();
    if (p > OF_GAME) {
        memcpy(c->ram + CLOCK_AT(c), &pic_clock, 4);
        c->r[5].d[0] = (uint64_t)(int64_t)(int32_t)pic_frame;
    }
    if (p == OF_SECOND || (p == OF_GAME && seen_first) || (p == OF_PICTURE && !seen_first)) return;
    GUEST_FN(scar_part_004ecf40)(c);
}
void GUEST_FN(scar_part_004fc7d0)(R5900Ctx *c);
HLE_FN(scar_part_004fc7d0)                                    /* the swap, the start of the frame */
{
    const int p = kept_from();
    if (p == OF_GAME || p == OF_SECOND) return;
    const int early = p == OF_PICTURE && seen_first;
    if (early && !seen_late) seen_end();                      /* before it: the game waits for what is seen, and for nothing of this */
    if (p == OF_PICTURE && second_copies) down(&complete);
    GUEST_FN(scar_part_004fc7d0)(c);
    if (early && !seen_late) swap_end();
    if (early && seen_late) seen_end();
}
#define GAMES(name) void GUEST_FN(name)(R5900Ctx *c); HLE_FN(name) { if (kept_from() <= OF_GAME) GUEST_FN(name)(c); }
GAMES(scar_part_004f2e20) GAMES(scar_part_0044e210) GAMES(scar_part_003ba830)
void GUEST_FN(scar_at_004ece00)(R5900Ctx *c);
HLE_FN(scar_at_004ece00)                                      /* the drawing */
{
    const int p = kept_from();
    if (p == OF_GAME) return;
    if (hle_side() == 1) scar_ahead(1, 8);
    c->r[5].d[0] = p ? (uint64_t)(int64_t)(int32_t)pic_frame : c->r[5].d[0];
    if (p == OF_SECOND) scar_draw_half_b(0);
    if (p != OF_PICTURE || !own2) { GUEST_FN(scar_at_004ece00)(c); return; }
    static R5900Ctx keep;
    halves_begin(c);
    keep = *c;
    if (!setjmp(cut)) { GUEST_FN(scar_at_004ece00)(c); both_end = 0; whole++; }
    else *c = keep;
}
void GUEST_FN(scar_part_004fc7a0)(R5900Ctx *c);
HLE_FN(scar_part_004fc7a0)                                    /* the frame's end */
{
    const int p = kept_from(), hands = p == OF_PICTURE && own2;
    if (p == OF_GAME) return;
    if (!hands || !both_end) GUEST_FN(scar_part_004fc7a0)(c);
    if (hands) halves_end();
}
static uint32_t pic_no;                /* the pile of copies the picture is at */
static double pic_began;
static void seen_end(void)
{
    stage = 1;
    find_seen(pic_no++);
    phase(4);
    took[8] += hle_host_seconds() - pic_began;
    up(&seen_done);
}
/* What the swap changed: was and the second hand's memory get it now, the game with the rest of the picture. By this thread alone: the game may be at the pile */
static void swap_end(void)
{
    static uint32_t list[BLOCKS];
    const int n = noted(own_marks_of, list);
    int k = 0;
    writes_at[2][0] = 0;
    for (; k < n; k++) writes_at[2][0] = find_in(list[k], wrote_swap, writes_at[2][0], sizeof wrote_swap / sizeof *wrote_swap);
#ifdef SCAR_TEST_HASH
    if (getenv("SCAR_SWAP")) for (int i = 0; i < writes_at[2][0]; i++) fprintf(stderr, "SWAP %07x\n", (unsigned)wrote_swap[i].at);
#endif
    if (own2) for (k = 0; k < n; k++) seen_list[seen_n++] = list[k];
}
static __attribute__((noinline)) void picture_thread(void)      /* its side is only known from here on */
{
    floats_here();
    up(&done);
#define no pic_no
    for (no = 1;; no++) {
        for (int k = 0; k < (seen_first ? 1 : 2); k++, no++) {                   /* the two piles of copies */
            down(&go);
            const double t = hle_host_seconds();
            if (seen_first) no = piles;                       /* (the game had piles of its own since) */
            pile_work(no, PICTURE);
            took[5] += hle_host_seconds() - t;
        }
        down(&go);
        const double t = pic_began = hle_host_seconds();
        scar_ahead(1, 0);
        phase(3);
        if (second_copies) up(&go2);
        stage = !seen_first;
        pic_from = pic;
        part(&pic, OF_PICTURE);
        find_writes();
        pile_work(no, PICTURE);
        pile_done();
#ifdef SCAR_TEST_HASH
        pair_seen();
#endif
        check(1);
        took[2] += hle_host_seconds() - t;
        phase(9);
        up(&done);
    }
#undef no
}
#ifdef __vita__
static int picture_main(SceSize n, void *a)
{
    (void)n; (void)a;
    SceKernelThreadInfo t;
    memset(&t, 0, sizeof t);
    t.size = sizeof t;
    if (sceKernelGetThreadInfo(sceKernelGetThreadId(), &t) < 0) { up(&done); return 0; }
    hle_beside_stack = (uintptr_t)t.stack;                    /* from here on this side is known by its stack */
    picture_thread();
    return 0;
}
#define WORKERS 6
static SceUID worker[WORKERS];         /* the threads that make a picture, see now_log() */
void scar_beside_worker(int k, int id) { worker[k] = id; }
static int helper_main(SceSize n, void *a) { (void)n; (void)a; helper_thread(); return 0; }
static int second_main(SceSize n, void *a)
{
    (void)n; (void)a;
    SceKernelThreadInfo t;
    memset(&t, 0, sizeof t);
    t.size = sizeof t;
    if (sceKernelGetThreadInfo(sceKernelGetThreadId(), &t) < 0) { up(&done2); return 0; }
    hle_beside_stack2 = (uintptr_t)t.stack;
    second_thread_runs();
    return 0;
}
static int thread_up(void)
{
    if (help) {                                                /* above the thread that gives the lists (0x100000F0): its handfuls are short, and others wait for them */
        const SceUID h = sceKernelCreateThread("scar_beside_help", helper_main, 0x100000E0, 0x4000, 0, scar_core4_or(SCE_KERNEL_CPU_MASK_USER_2), NULL);
        if (h < 0 || sceKernelStartThread(h, 0, NULL) < 0) { help = 0; LOG("BESIDE: no helper (%08x)\n", (unsigned)h); }
        else worker[3] = h;
    }
    /* below the sound's mixer (0x10000110) and the card's reader, which may want the same core for a moment */
    static const int masks[3] = {SCE_KERNEL_CPU_MASK_USER_0, SCE_KERNEL_CPU_MASK_USER_1, SCE_KERNEL_CPU_MASK_USER_2};
    const SceUID t = sceKernelCreateThread("scar_beside", picture_main, 0x10000114, HLE_BESIDE_STACK, 0, masks[core >= 0 && core < 3 ? core : 1], NULL);
    const int e = t < 0 ? t : sceKernelStartThread(t, 0, NULL);
    worker[1] = t;
    if (e < 0) { LOG("BESIDE: no thread (%08x)\n", (unsigned)e); return 0; }
    down(&done);
    if (!hle_beside_stack) LOG("BESIDE: the thread does not know its stack\n");
    if (own2) {                        /* (under the thread that gives the lists to the GPU) */
        const SceUID h = sceKernelCreateThread("scar_beside_2", second_main, 0x10000114, HLE_BESIDE_STACK, 0, masks[core2 >= 0 && core2 < 3 ? core2 : 2], NULL);
        const int f = h < 0 ? h : sceKernelStartThread(h, 0, NULL);
        if (f >= 0) { worker[2] = h; down(&done2); }
        if (!hle_beside_stack2) { own2 = NULL; LOG("BESIDE: no second thread (%08x): one makes the whole picture\n", (unsigned)f); }
    }
    return hle_beside_stack != 0;
}
#else
static void *picture_main(void *a) { (void)a; picture_thread(); return NULL; }
static void *helper_main(void *a) { (void)a; helper_thread(); return NULL; }
static void *second_main(void *a) { (void)a; second_thread_runs(); return NULL; }
static int thread_up(void)
{
    pthread_t t, h;
    if (help && pthread_create(&h, NULL, helper_main, NULL)) help = 0;
    pthread_attr_t a;
    void *stack = aligned_alloc(4096, HLE_BESIDE_STACK);
    if (!stack) return 0;
    hle_beside_stack = (uintptr_t)stack;
    pthread_attr_init(&a); pthread_attr_setstack(&a, stack, HLE_BESIDE_STACK);
    if (pthread_create(&t, &a, picture_main, NULL)) return 0;
    down(&done);
    if (own2) {
        void *other = aligned_alloc(4096, HLE_BESIDE_STACK);
        if (!other) return 0;
        hle_beside_stack2 = (uintptr_t)other;
        pthread_attr_setstack(&a, other, HLE_BESIDE_STACK);
        if (pthread_create(&t, &a, second_main, NULL)) return 0;
        down(&done2);
    }
    return 1;
}
#endif
#define GUARD 0x10000u                 /* the converted code may reach a little past both ends: PS2RC's guest RAM has the same */
static int ready_up(void)              /* once: the memory and the thread. 0: the game goes on as without this file */
{
    static int tried;
    if (tried++) return own != NULL;
    uint8_t *o = room(HLE_RAM_SIZE + 2 * GUARD), *w = o ? room(HLE_RAM_SIZE) : NULL, *v = w ? room(4096) : NULL;
    if (v && sem_up(&go, "scar_beside_go") && sem_up(&done, "scar_beside_done") && sem_up(&more, "scar_beside_more") && sem_up(&seen_done, "scar_beside_seen") && sem_up(&complete, "scar_beside_list")) {
        memset(o, 0xEE, GUARD); memset(o + GUARD + HLE_RAM_SIZE, 0xEE, GUARD);
        own = o + GUARD; was = w;
        if (halves) {
            uint8_t *q = room(HLE_RAM_SIZE + 2 * GUARD), *r = q ? room(4096) : NULL;
            if (r && sem_up(&go2, "scar_beside_go2") && sem_up(&done2, "scar_beside_done2")) {
                memset(q, 0xEE, GUARD); memset(q + GUARD + HLE_RAM_SIZE, 0xEE, GUARD);
                own2 = q + GUARD;
                hle_ram_of[2] = hle_spr_of[2] = own2; hle_marks_at[2] = own2_marks_of + 256 - ((uintptr_t)own2 >> 8);
                hle_in_intr_of[2] = 1; hle_cur_of[2] = &second_thread; rt_vu0_mem_of[2] = r;
            } else LOG("BESIDE: no memory for a second thread: one makes the whole picture\n");
        }
        hle_ram_of[1] = hle_spr_of[1] = own; hle_marks_at[1] = own_marks_of + 256 - ((uintptr_t)own >> 8);
        hle_in_intr_of[1] = 1;                                /* no interrupts and no other threads in it */
        hle_cur_of[1] = &pic_thread;
        rt_vu0_mem_of[1] = v;
        floats_of_game();
        if (thread_up()) { second_copies = copies && own2 && seen_first; return 1; }
        own = NULL;
    }
    LOG("BESIDE: not possible here, the picture is made by the game's thread\n");
    scar_beside = 0;
    return 0;
}
static void picture_start(R5900Ctx *c, uint32_t frame)
{
    pic_thread = *hle_cur;
    pic = *c;
    pic.ram = own; pic.marks = hle_marks_at[1]; pic.backedges = &hle_backedge_of[1]; pic.near = rc_near_of[1];
    pic_frame = frame;
    memcpy(rt_vu0_mem_of[1], rt_vu0_mem_of[0], 4096); rt_vu0_itop_of[1] = rt_vu0_itop_of[0];
    hle_frame_of[1] = hle_frame_of[0];
    then.vtime = hle_vtime_of[1] = hle_vtime_of[0];
    then.intc = hle_intc_stat_of[1] = hle_intc_stat_of[0];
    then.dmac = hle_dmac_stat_of[1] = hle_dmac_stat_of[0];
    then.csr = hle_gs_csr_of[1] = hle_gs_csr_of[0];
    scar_beside_gs(1);
    waiting = 1; seeing = seen_first;
    up(&go);
    if (scar_beside == 1) { down(&done); up(&done); }
#ifdef SCAR_TEST_HASH
    if (seen_first && getenv("SCAR_SEEN_WAIT")) { down(&seen_done); up(&seen_done); }
#endif
}
#ifdef SCAR_TEST_HASH
static void near(void)                 /* SCAR_LOST=1: a pointer the picture changed with one the game changed close to it: a list that both sides work on */
{
    static int on = -1; if (on < 0) on = tell_lost();
    if (on) for (int h = 0; h < 2; h++) for (int k = 0; k < writes[h]; k++) {
        const Wrote *const wrote = wrote_by[h];
        const uint32_t a = wrote[k].at;
        if (renewed[a >> 8] >> (a >> 3 & 31) & 1 || !(place(wrote[k].was) || place(wrote[k].now)) || a < 0x4000) continue;
        for (uint32_t b = a - 16; b <= a + 16; b += 4) {
            uint32_t g, w; memcpy(&g, hle_ram + b, 4); memcpy(&w, was + b, 4);
            if (g == w || !(place(g) || place(w)) || (b == a && g == wrote[k].now)) continue;
            fprintf(stderr, "NEAR %llu %07x: %08x to %08x; the game %07x: %08x to %08x\n", (unsigned long long)jobs, (unsigned)a, (unsigned)wrote[k].was, (unsigned)wrote[k].now, (unsigned)b, (unsigned)w, (unsigned)g);
            break;
        }
    }
}
#else
#define near()
#endif

/* The words from .. to of what the picture changed, those of its thread and then those of the helper */
static void take_words(int at, int from, int to)
{
    uint8_t *const ram = hle_ram_of[0];
    uint32_t n_given = 0, n_both = 0, n_gone = 0, n_lost = 0;
    const int first = writes_at[at][0];
    for (int k = from; k < to; k++) {
        const Wrote *const e = k < first ? &wrote_at[at][0][k] : &wrote_at[at][1][k - first];
        const uint32_t a = e->at, w = e->was, o = e->now;
        uint32_t m;
        if (!(k & 1) && k + 16 < to) ahead(e + 24), ahead(ram + (e[k + 16 < first || k >= first ? 16 : 0].at & (HLE_RAM_SIZE - 1)));
        memcpy(&m, ram + a, 4);
        if (m == o) continue;
#ifdef SCAR_TEST_HASH
        if (!at && a - 0x80AA80u < 8 && getenv("SCAR_DICE")) continue;       /* the look's throws of the dice are not the game's: to compare two orders of the rest */
#endif
        if (renewed[a >> 8] >> (a >> 3 & 31) & 1) {
            n_gone++; __atomic_fetch_or(&hle_marks_of[256 + (a >> 8)], 1u << (a >> 5 & 7), __ATOMIC_RELAXED);      /* (two threads are at it) */
#ifdef SCAR_TEST_HASH
            if (tell_lost()) fprintf(stderr, "GONE %llu %07x was %08x game %08x picture %08x\n", (unsigned long long)jobs, (unsigned)a, (unsigned)w, (unsigned)m, (unsigned)o);
#endif
            continue;
        }
        if (m == w) { memcpy(ram + a, &o, 4); n_given++; continue; }
        /* both sides changed it. Different bytes (a flag beside a count of uses): both changes stay. A count: both differences stay. Else, and of a place in memory, the game's */
        uint32_t mine = 0;
        for (int b = 0; b < 32; b += 8) if ((o ^ w) >> b & 255) mine |= 255u << b;
        const int32_t up = (int32_t)(o - w), its = (int32_t)(m - w);
        const int places = a - 0x81FAD0u < 0x30 || a - 0x80AA80u < 8 || are_places(w, m, o);      /* (the lists of hits, upwards too; the state of the random numbers) */
        if (!places && !((m ^ w) & mine)) { m = (m & ~mine) | (o & mine); n_both++; }
        else if (!places && up >= -4096 && up <= 4096 && its >= -65536 && its <= 65536) { m += (uint32_t)up; n_both++; }
        else {
            n_lost++; __atomic_fetch_add(&lost_pages[a >> 12], 1, __ATOMIC_RELAXED);
#ifdef SCAR_TEST_HASH
            if (tell_lost()) fprintf(stderr, "LOST %llu %07x was %08x game %08x picture %08x\n", (unsigned long long)jobs, (unsigned)a, (unsigned)w, (unsigned)m, (unsigned)o);
#endif
            continue;
        }
        memcpy(ram + a, &m, 4);
    }
    __atomic_fetch_add(&given, n_given, __ATOMIC_RELAXED); __atomic_fetch_add(&both, n_both, __ATOMIC_RELAXED);
    __atomic_fetch_add(&gone, n_gone, __ATOMIC_RELAXED); __atomic_fetch_add(&lost, n_lost, __ATOMIC_RELAXED);
}
static void leave_now(void);
static void take_writes(int at)       /* (with the helper only once the picture is done: there is one pile) */
{
    if (at) take_words(2, 0, writes_at[2][0]), writes_at[2][0] = 0;       /* the swap's come before what the drawing made of them */
    give_stage = at; give_n = writes_at[at][0] + writes_at[at][1];
    if (!at || !seen_first || !help) { take_words(at, 0, give_n); return; }
    pile_new(NULL, (give_n + UNIT - 1) / UNIT, 4);
    pile_work(piles, GAME);
    pile_done();
}
static int noted_by_two(uint8_t *table, uint32_t *list)
{
    int n = 0;
    part_table = table;
    pile_new(NULL, PARTS * HANDFUL, 5);
    pile_work(piles, GAME);
    pile_done();
    for (int k = 0; k < PARTS; k++) { memcpy(list + n, part_list[k], part_n[k] * sizeof *list); n += part_n[k]; }
    return n;
}
/* What is seen is the game's again from here on, as if it had looked itself: nothing it does before the people and the cars move (0048fd40) reads it or changes it. That was
   looked for word by word; the test is the game's memory, which is the same after every picture as when it waits before the people think (004888f0, --beside-think 0) */
static void tell_moves(int part);
static void seen_back(void)
{
    if (!seeing) return;
    const double t = hle_host_seconds();
    down(&seen_done);
    took[4] += hle_host_seconds() - t; took[12] += hle_host_seconds() - t;
    seeing = 0;
    phase(2);
    take_writes(0);
    tell_moves(0);
}
void GUEST_FN(scar_beside_think)(R5900Ctx *c);
HLE_FN(scar_beside_think) { if (!hle_side() && !think_first) seen_back(); GUEST_FN(scar_beside_think)(c); }
void GUEST_FN(scar_beside_people)(R5900Ctx *c);
HLE_FN(scar_beside_people) { if (!hle_side()) seen_back(); GUEST_FN(scar_beside_people)(c); }
/* A page of texts and signs of the screen (its class's drawing: 006bbd50) has three bytes at +429, one for each of its layers: "what is on it changed". Whoever changes a text
   sets one, the picture's part clears it and notes which textures the letters need (+432..). When a text changed while the picture was being made and the byte was still
   set from the change before, the game set what was set already: take_words() saw no change of the game's and the picture's clearing stood. The page then kept what it had
   noted for the old text: none for one that was empty (the message "There are no free slots.." was a blank red box), and the map's marks could stay behind. So what the
   game sets meanwhile is noted here, and set again after the picture's results. That costs at most a page looked through once more */
static struct { uint32_t page, set; } anew_of[64];
static int n_anew;
static uint64_t pages_anew;
#define PAGE_FLAGS 428                 /* the word: is it seen, and the three bytes */
static void pages_again(void)          /* (the game's side, the results are taken) */
{
    uint8_t *const ram = hle_ram_of[0];
    for (int k = 0; k < n_anew; k++) {
        const uint32_t a = RAM(anew_of[k].page + PAGE_FLAGS);
        uint32_t v; memcpy(&v, ram + a, 4);
        if (renewed[a >> 8] >> (a >> 3 & 31) & 1 || (v | anew_of[k].set) == v) continue;      /* (it is gone, or a new one's that the picture did not have) */
        v |= anew_of[k].set;
        memcpy(ram + a, &v, 4); HLE_NOTE(ram + a, 4);
        pages_anew++;
    }
    n_anew = 0;
}
static void page_changes(R5900Ctx *c, void (*change)(R5900Ctx *))      /* 006bece0, 006bf6b0, 006bf8e0(page, ..): all that set them */
{
    const uint32_t page = ARG(0);
    if (n_anew == (int)(sizeof anew_of / sizeof *anew_of) && !hle_side()) scar_beside_settle();      /* no room for one more: the results are taken first */
    change(c);
    if (!waiting || hle_side()) return;
    uint32_t set; memcpy(&set, hle_ram + RAM(page + PAGE_FLAGS), 4);
    set &= 0x01010100;
    if (!set) return;
    int k = 0; while (k < n_anew && anew_of[k].page != page) k++;
    if (k == n_anew) { anew_of[n_anew].page = page; anew_of[n_anew++].set = 0; }
    anew_of[k].set |= set;
}
void GUEST_FN(scar_page_006bece0)(R5900Ctx *c);
HLE_FN(scar_page_006bece0) { page_changes(c, GUEST_FN(scar_page_006bece0)); }
void GUEST_FN(scar_page_006bf6b0)(R5900Ctx *c);
HLE_FN(scar_page_006bf6b0) { page_changes(c, GUEST_FN(scar_page_006bf6b0)); }
void GUEST_FN(scar_page_006bf8e0)(R5900Ctx *c);
HLE_FN(scar_page_006bf8e0) { page_changes(c, GUEST_FN(scar_page_006bf8e0)); }
/* The marks that move over the map (the X, the drops, the police: 006be950(page, matrix, colour, sign)) are put in a list of the page for one picture: +212 the list, 96 bytes
   each, +216 how many. The picture's part draws them and empties the list. What the game puts there meanwhile comes after those that are being drawn; take_words() then takes
   those off the count, and the ones that stay have to move to the front, or the first mark ever put there is drawn for ever */
#define MARK_LIST 212
#define MARK_COUNT 216
#define MARK_SIZE 96
static struct { uint32_t page, count; } marked[16];
static int n_marked;
static uint64_t marks_moved;
static uint32_t word_of_game(uint32_t a) { uint32_t v; memcpy(&v, hle_ram_of[0] + RAM(a), 4); return v; }
void GUEST_FN(scar_page_006be950)(R5900Ctx *c);
HLE_FN(scar_page_006be950)
{
    const uint32_t page = ARG(0);
    if (waiting && !hle_side()) {
        int k = 0; while (k < n_marked && marked[k].page != page) k++;
        if (k == (int)(sizeof marked / sizeof *marked)) scar_beside_settle();      /* no room for one more: the results are taken first */
        else if (k == n_marked) marked[n_marked++].page = page;
    }
    GUEST_FN(scar_page_006be950)(c);
}
static void marks_before(void) { for (int k = 0; k < n_marked; k++) marked[k].count = word_of_game(marked[k].page + MARK_COUNT); }
static void marks_after(void)
{
    for (int k = 0; k < n_marked; k++) {
        const uint32_t list = RAM(word_of_game(marked[k].page + MARK_LIST)), was_n = marked[k].count, n = word_of_game(marked[k].page + MARK_COUNT);
        if (!list || n >= was_n || !n || was_n > 1024 || list + was_n * MARK_SIZE > HLE_RAM_SIZE) continue;
        memmove(hle_ram_of[0] + list, hle_ram_of[0] + list + (was_n - n) * MARK_SIZE, n * MARK_SIZE);
        HLE_NOTE(hle_ram_of[0] + list, n * MARK_SIZE);
        marks_moved += n;
    }
    n_marked = 0;
}
static void give_back(void)
{
    if (!waiting) return;
    seen_back();
    double t = hle_host_seconds();
    down(&done);
    took[4] += hle_host_seconds() - t;
    waiting = 0;
    scar_beside_gs(0);
    hle_intc_stat_of[0] = bits(hle_intc_stat_of[0], then.intc, hle_intc_stat_of[1]);
    hle_dmac_stat_of[0] = bits(hle_dmac_stat_of[0], then.dmac, hle_dmac_stat_of[1]);
    hle_gs_csr_of[0] = bits(hle_gs_csr_of[0], then.csr, hle_gs_csr_of[1]);
    if (writes[0] + writes[1] > writes_most) writes_most = writes[0] + writes[1];
    late_time += hle_vtime_of[1] - then.vtime;
    near();
    marks_before();
    take_writes(1);
    marks_after();
    pages_again();
    tell_moves(1);
    leave_now();
}

/* What a job takes from the game's heaps comes from a block of its own: the heaps' lists would be changed on both sides at once. What it gives back that is not
   from there waits until the job's results are taken, and so does what the game gives back that is */
#undef BLOCK_AT
#undef BLOCK
#define BLOCK_AT 0x580000u              /* in the game's own code: that is compiled in here, and nothing reads it as data. (From one of the game's heaps it was missed:
                                           a street that arrived had no room for its last things) */
#define BLOCK (1536u << 10)              /* (512 KB of it was too little: the people of the mansion's garden and the scenes before it filled the first hand's half on the Vita, and
                                           the game ended on something it had not got) */
_Static_assert(BLOCK_AT >= HLE_CODE_LO && BLOCK_AT + BLOCK <= HLE_CODE_HI, "the block is not in the game's code");
#define PIECES 4096
#define LATER 4096                     /* (a street that leaves gives back hundreds of things) */
static struct { uint32_t at, size; } piece_of[2][PIECES];      /* in order of place */
static int pieces_of[2], most;
#define HALF_BLOCK (BLOCK / 2)          /* each hand's: so the places do not depend on who comes first */
static uint32_t reach;                 /* the most of it ever in use */
static struct { uint32_t heap, at; int kind; } later_of[2][LATER];
static uint32_t freed[LATER];
static int laters_of[2], freeds;
static uint32_t other_of[2][LATER];       /* pieces of the other hand's half that a hand gave back: when both are done */
static int others_of[2];
static uint64_t taken, missed, odd, settles;

#ifdef SCAR_TEST_HASH
static uint32_t half_block(void)      /* SCAR_BLOCK=bytes: as if there were less of it; SCAR_BLOCK_FROM=picture: from then on */
{
    static uint32_t n; static uint64_t since;
    if (!n) { n = getenv("SCAR_BLOCK") ? (uint32_t)atoi(getenv("SCAR_BLOCK")) : HALF_BLOCK; since = getenv("SCAR_BLOCK_FROM") ? (uint64_t)atoll(getenv("SCAR_BLOCK_FROM")) : 0; }
    return jobs >= since ? n : HALF_BLOCK;
}
#else
#define half_block() HALF_BLOCK
#endif
#define piece piece_of[h]
#define pieces pieces_of[h]
static uint32_t piece_take(uint32_t size, uint32_t even)
{
    const int h = hle_side() == 2;
    const uint32_t from = BLOCK_AT + h * HALF_BLOCK;
    if (even < 16) even = 16;
    size = (size + 31) & ~15u;
    uint32_t end = from, at = 0;
    int k = 0;
    for (;; k++) {
        at = (end + even - 1) & ~(even - 1);
        const uint32_t next = k < pieces && piece[k].at < from + half_block() ? piece[k].at : from + half_block();
        if (at <= next && next - at >= size) break;
        if (k == pieces) return 0;
        end = piece[k].at + piece[k].size;
    }
    if (pieces == PIECES) return 0;
    memmove(piece + k + 1, piece + k, (pieces - k) * sizeof *piece);
    piece[k].at = at; piece[k].size = size;
    if (++pieces > most) most = pieces;
    if (at + size - from > reach) reach = at + size - from;
    return at;
}
static void piece_give(uint32_t at)
{
    const int h = at - BLOCK_AT >= HALF_BLOCK;
    int k = 0;
    for (int to = pieces; k < to;) { const int mid = (k + to) >> 1; if (piece[mid].at < at) k = mid + 1; else to = mid; }
    if (k == pieces || piece[k].at != at) { odd++; return; }
    memmove(piece + k, piece + k + 1, (--pieces - k) * sizeof *piece);
}
#undef piece
#undef pieces
static int in_block(uint32_t a) { return a - BLOCK_AT < BLOCK; }
/* What the second hand took on the way to its half, and has not given back. Of the things that both had before the picture the first hand's giving back counts, but these are
   the second's alone: they go when it gives them, and all of them when the picture had no cut and its work is dropped. (They stayed: 568 bytes for each picture without a
   cut, until the block was full and the game ended on it, minutes after a nearly empty screen) */
static uint32_t early[1024];
static int n_early;
static uint64_t early_kept;
static int early_give(uint32_t at)
{
    for (int k = n_early; k-- > 0;) if (early[k] == at) { early[k] = early[--n_early]; piece_give(at); return 1; }
    return 0;
}
static void early_end(void)            /* both hands are done */
{
    if (both_end) early_kept += n_early; else for (int k = 0; k < n_early; k++) piece_give(early[k]);
    n_early = 0;
}

/* What the game itself takes or gives back while a picture is made: the picture may still have written to what was there before. Those words are the game's alone */
static struct { uint32_t at, size; } fresh[8192];
static int freshes;
static inline void renewed_bits(uint32_t at, uint32_t size, int on)      /* of the eights from at's to that of the last byte */
{
    const uint32_t a = at >> 3, z = (at + size - 1) >> 3;
    for (uint32_t w = a >> 5; w <= z >> 5; w++) {
        const uint32_t m = (w == a >> 5 ? ~0u << (a & 31) : ~0u) & (w == z >> 5 ? ~0u >> (31 - (z & 31)) : ~0u);
        if (on) renewed[w] |= m; else renewed[w] &= ~m;
    }
}
static void renew(uint32_t at, uint32_t size)
{
    if (!waiting || !at) return;
    at &= HLE_RAM_SIZE - 1;
    if (at + size > HLE_RAM_SIZE) return;
    if (freshes < 8192) { fresh[freshes].at = at; fresh[freshes].size = size; }      /* more than that: all of the bits are cleared */
    freshes++;
    renewed_bits(at, size, 1);
}
static void renewed_none(void)
{
    if (freshes > 8192) { memset(renewed, 0, sizeof renewed); freshes = 0; return; }
    for (int k = 0; k < freshes; k++) memset(renewed + (fresh[k].at >> 8), 0, 4 * (((fresh[k].at + fresh[k].size - 1) >> 8) - (fresh[k].at >> 8) + 1));
    freshes = 0;
}

/* What is seen makes the drawables of the scenery that arrives, which stay for long: they come from the game's own heap, as without this file. The game goes on
   meanwhile, so one at a time is in the heaps (heap_mine()), and the function works in the game's memory. What is there now is what this side has to find too. The heap for one frame (vtable 007e9050) is opened by this side itself: that is as in its own memory */
static int heap_who = -1, heap_deep;
static void heap_mine(void)
{
    if (!seen_first) return;
    const int me = hle_side();
#ifdef SCAR_TEST_HASH
    if (!me && seeing && tell_order()) { down(&seen_done); up(&seen_done); }      /* the places do not depend on who comes first */
#endif
    if (__atomic_load_n(&heap_who, __ATOMIC_ACQUIRE) != me) for (int no = -1; !__atomic_compare_exchange_n(&heap_who, &no, me, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED); no = -1) rest();
    heap_deep++;
}
static void heap_yours(void) { if (seen_first && !--heap_deep) __atomic_store_n(&heap_who, -1, __ATOMIC_RELEASE); }
static uint64_t kept;
static uint8_t *aside_ram[3], *aside_marks[3];
static R5900Ctx to_game(const R5900Ctx *c)                    /* this side works in the game's memory, until to_own() */
{
    const int me = hle_side();
    R5900Ctx k = *c;
    heap_mine();
    aside_ram[me] = hle_ram_of[me]; aside_marks[me] = hle_marks_at[me];
    hle_ram_of[me] = hle_spr_of[me] = hle_ram_of[0]; hle_marks_at[me] = hle_marks_at[0];
    k.ram = hle_ram_of[0]; k.marks = hle_marks_at[0];
    k.r[29].d[0] = BLOCK_AT - 64;                             /* a stack in the game's code, like the block */
    return k;
}
static void to_own(void)
{
    const int me = hle_side();
    hle_ram_of[me] = hle_spr_of[me] = aside_ram[me]; hle_marks_at[me] = aside_marks[me];
    heap_yours();
}
static int for_one_frame(uint32_t entry) { return word(word(entry + 48)) == 0x7E9050; }
static void real_take(R5900Ctx *c, uint32_t size, void (*take)(R5900Ctx *))
{
    if (c->ram == hle_ram_of[0] || for_one_frame(ARG(0))) {
        take(c);                                              /* (or a small heap takes a new part from the big one) */
        return;
    }
    R5900Ctx k = to_game(c);
    take(&k);
    const uint32_t at = k.r[2].w[0], a = at & (HLE_RAM_SIZE - 1);
    size = (size + 3) & ~3u;                                  /* what changed is looked for by words: the last one too has to be the game's as it was */
    if (at && a + size <= HLE_RAM_SIZE) {
        /* the bits are of eight bytes: a word beside, before the first or after the last (the next block's header), that was not to be taken from this side
           would be now, with what this side had there of an earlier use. It ruined the heap when the game's header was the same as before the picture */
        const uint32_t beside[2] = {a - 4, a + size};
        for (int k = 0; k < 2; k++) if ((beside[k] & 4) == (k ? 4u : 0u) && beside[k] < HLE_RAM_SIZE && renewed[beside[k] >> 8] >> (beside[k] >> 3 & 31) & 1) {
            memcpy(own + beside[k], hle_ram_of[0] + beside[k], 4); memcpy(was + beside[k], own + beside[k], 4);
            if (own2) memcpy(own2 + beside[k], own + beside[k], 4);
        }
        renewed_bits(a, size, 0);
        memcpy(own + a, hle_ram_of[0] + a, size); memcpy(was + a, own + a, size);
        if (own2) memcpy(own2 + a, own + a, size);
        if (second_copies)                                    /* that hand may be copying just there: once more in second_has_seen() */
            for (uint32_t l = (a - 4) & ~31u; l < a + size + 4 && l < HLE_RAM_SIZE; l += 32) own_marks_of[256 + (l >> 8)] |= (uint8_t)(1u << (l >> 5 & 7));
        kept++;
    }
    to_own();
    RET(at);
}

#define SMALL_HEAP 0x80F778u            /* the first heap's entry: for things of a moment. They come from the block, as when the picture is drawn */
static int from_game(const R5900Ctx *c, uint32_t size) { return !stage && size && hle_side() == 1 && (ARG(0) != SMALL_HEAP || c->ram == hle_ram_of[0]); }
static void job_take(R5900Ctx *c, uint32_t size, uint32_t even, void (*take)(R5900Ctx *))
{
    const uint32_t at = piece_take(size, even);
    taken++;
    if (at && hle_side() == 2 && entry[2] != 1 && n_early < (int)(sizeof early / sizeof *early)) early[n_early++] = at;
    if (!at && size) {                                        /* the block is full: from the game's own heap, as without this file (what the picture was not given ends the game) */
        if (missed++ < 20) LOG("BESIDE: no room for %u bytes (even %u) with %d pieces, from %08x\n", (unsigned)size, (unsigned)even, pieces_of[hle_side() == 2], c->r[31].w[0]);
        if (seen_first && c->ram != hle_ram_of[0] && !for_one_frame(ARG(0))) {
            real_take(c, size, take);
            return;
        }
    }
    RET(at);
}
static void no_room(const R5900Ctx *c, uint32_t size)
{
    static int n;
    if (n++ < 20) LOG("HEAP: blank %llu: heap %u has no %u bytes\n", (unsigned long long)hle_frame, (unsigned)gw(c->r[28].w[0] - 11532), (unsigned)size);
}
/* the entries of the game's table of heaps (vtable 007ddf10): take +24, +36 (even); give back +28, +40 */
void GUEST_FN(scar_heap_take)(R5900Ctx *c);
HLE_FN(scar_heap_take)                                        /* (entry, bytes) */
{
    const uint32_t size = ARG(1);
    if (hle_side()) { if (from_game(c, size)) real_take(c, size, GUEST_FN(scar_heap_take)); else job_take(c, size, 16, GUEST_FN(scar_heap_take)); return; }
    heap_mine();
    GUEST_FN(scar_heap_take)(c);
    if (size && !c->r[2].w[0]) no_room(c, size);
    if (size) renew(c->r[2].w[0], size);
    heap_yours();
}
void GUEST_FN(scar_heap_take_even)(R5900Ctx *c);
HLE_FN(scar_heap_take_even)                                   /* (entry, bytes, even) */
{
    const uint32_t size = ARG(1);
    if (hle_side()) { if (from_game(c, size)) real_take(c, size, GUEST_FN(scar_heap_take_even)); else job_take(c, size, ARG(2), GUEST_FN(scar_heap_take_even)); return; }
    heap_mine();
    GUEST_FN(scar_heap_take_even)(c);
    if (size && !c->r[2].w[0]) no_room(c, size);
    if (size) renew(c->r[2].w[0], size);
    heap_yours();
}
void GUEST_FN(scar_heap_give)(R5900Ctx *c);
void GUEST_FN(scar_heap_give_even)(R5900Ctx *c);
static void (*const gives[2])(R5900Ctx *) = {GUEST_FN(scar_heap_give), GUEST_FN(scar_heap_give_even)};
static void late_gives(R5900Ctx *c)                          /* what the last picture gave back: only once its results are taken */
{
    if (waiting) return;
    for (int h = 0; h < 2; h++) {
        for (int k = 0; k < others_of[h]; k++) piece_give(other_of[h][k]);
        others_of[h] = 0;
        if (!laters_of[h]) continue;
        const R5900Ctx keep = *c;
        const int n = laters_of[h];
        laters_of[h] = 0;
        for (int k = 0; k < n; k++) { *c = keep; c->r[4].d[0] = later_of[h][k].heap; c->r[5].d[0] = later_of[h][k].at; gives[later_of[h][k].kind](c); }
        *c = keep;
    }
}
/* the second hand on the way to its half: the first gives the same back */
static uint64_t twice;
static int before_cut(void) { if (hle_side() != 2 || entry[2] == 1) return 0; twice++; return 1; }
static int give_piece(uint32_t at)
{
    if (!in_block(at)) return 0;
    if (hle_side()) {
        const int h = hle_side() == 2;
        if (hle_side() == 2 && n_early && early_give(at)) return 1;
        if (before_cut()) return 1;
        if ((at - BLOCK_AT >= HALF_BLOCK) == h) piece_give(at);
        else if (others_of[h] == LATER) hle_die(NULL, "the picture gives back too much");
        else other_of[h][others_of[h]++] = at;
        return 1;
    }
    if (!waiting) { piece_give(at); return 1; }
    if (freeds == LATER) hle_die(NULL, "the game gives back too much");
    freed[freeds++] = at;
    return 1;
}
void GUEST_FN(scar_delete)(R5900Ctx *c);
HLE_FN(scar_delete) { if (!give_piece(ARG(0))) GUEST_FN(scar_delete)(c); }      /* 0075f0a0(place): they look for the heap by the place */
void GUEST_FN(scar_delete_even)(R5900Ctx *c);
HLE_FN(scar_delete_even) { if (!give_piece(ARG(0))) GUEST_FN(scar_delete_even)(c); }      /* 0075f050 */
static void give_now(R5900Ctx *c, int kind);
static void give(R5900Ctx *c, int kind)                       /* (entry, place) */
{
    const uint32_t at = ARG(1);
    if (!at || give_piece(at)) return;
    if (hle_side() == 1 && !stage) {                          /* what is seen: at once, some of its heaps have no room for another picture's things */
        if (c->ram == hle_ram_of[0] || for_one_frame(ARG(0))) { gives[kind](c); return; }
        R5900Ctx k = to_game(c);
        give_now(&k, kind);
        to_own();
        return;
    }
    if (hle_side()) {
        const int h = hle_side() == 2;
        if (before_cut()) return;
        if (laters_of[h] == LATER) hle_die(NULL, "the picture gives back too much");
        later_of[h][laters_of[h]].heap = ARG(0); later_of[h][laters_of[h]].at = at; later_of[h][laters_of[h]++].kind = kind;
        return;
    }
    heap_mine();
    give_now(c, kind);
    heap_yours();
}
static void give_now(R5900Ctx *c, int kind)
{
    const uint32_t at = ARG(1);
    if (waiting) {
        uint32_t heap, v, size;
        memcpy(&heap, hle_ram + RAM(ARG(0) + 48), 4); memcpy(&v, hle_ram + RAM(heap), 4); memcpy(&size, hle_ram + RAM(at - 4), 4);
        if (v == 0x8047B0) renew(at, (size & ~7u) - 4);        /* (the word before its header is still the block's before it.) The smaller heaps: half words, in eights */
        else if (v == 0x804810) renew(at - 2, ((((size >> 16) - 1) & 0xFFFF) >> 1) << 3);
        else renew(at, 8);
    }
    gives[kind](c);
}
/* a heap ends (0038f420, its entry's destructor), with a street that is left: before that, whatever the picture's part still has to do with it */
void GUEST_FN(scar_heap_end)(R5900Ctx *c);
HLE_FN(scar_heap_end)
{
    if (hle_side()) hle_die(c, "the picture's part ends a heap");
    scar_beside_settle();
    late_gives(c);
    GUEST_FN(scar_heap_end)(c);
}
HLE_FN(scar_heap_give) { give(c, 0); }
HLE_FN(scar_heap_give_even) { give(c, 1); }
void scar_beside_settle(void)                                  /* the game's side is about to use the hardware, or to draw */
{
    if (!waiting || hle_side()) return;
    settles++;
    give_back();
}
/* 004f5880(the table of the groups by shader, the drawn thing): what it has in the groups is taken out, on lists the picture's part takes from too. The game does it
   when a thing goes (a shot, a wreck), and for one that stays and only changes its looks (004fc280: a face, the light of a sign), in every frame of a fight. Waiting for
   the picture there made the two sides one after the other, so for these it is put off until the picture's results are taken; before anything else happens to the thing */
static struct { uint32_t groups, thing; } leaves[256];
static int n_leaves, anew;
static uint64_t put_off;
void GUEST_FN(scar_groups_leave)(R5900Ctx *c);
static void leave_now(void)                                   /* (the game's side, nothing waiting) */
{
    if (!n_leaves) return;
    R5900Ctx k = hle_cur->c;
    k.ram = hle_ram_of[0]; k.marks = hle_marks_at[0];
    const int n = n_leaves;
    n_leaves = 0;
    for (int i = 0; i < n; i++) {
        k.r[29].d[0] = BLOCK_AT - 4096;                       /* a stack in the game's code, like to_game()'s: this may be in the middle of a function */
        k.r[4].d[0] = leaves[i].groups; k.r[5].d[0] = leaves[i].thing;
        GUEST_FN(scar_groups_leave)(&k);
    }
}
/* 00688a10(a thing that moves by itself): it has come to another of its moves, and whoever listens is told: a step is heard and leaves its print, dust, a splash. Most are
   told while the game looks at what is seen, which is the picture's part here: a sound was begun there at the same time as one of the game's, out of the same pool of
   the sound's memory. Both got the same place, and the game later fell over what was left of one (in 1 of 6 fights of a minute and a half on the PC). So the picture's
   part only notes who moved, and the game tells the listeners when it has the results. */
static struct { uint32_t who, kind, move; } moves[2][256];             /* 0: while it looked at what is seen; 1: later. The game takes the first while the second still grows */
static int n_moves[2];
static uint64_t moves_told, moves_gone;
void GUEST_FN(scar_moves)(R5900Ctx *c);
HLE_FN(scar_moves)
{
    if (!hle_side()) { GUEST_FN(scar_moves)(c); return; }
    if (hle_side() == 2 && before_cut()) return;                      /* the first hand does the same */
    const int part = hle_side() == 2 || stage, k = __atomic_fetch_add(&n_moves[part], 1, __ATOMIC_RELAXED);
    if (k >= 256) return;
    const uint32_t who = ARG(0);
    memcpy(&moves[part][k].kind, c->ram + RAM(who), 4); memcpy(&moves[part][k].move, c->ram + RAM(who + 60), 4);
    moves[part][k].who = who;
}
static void tell_moves(int part)       /* (the game's side, the results are taken) */
{
    const int n = n_moves[part] < 256 ? n_moves[part] : 256;
    n_moves[part] = 0;
    if (!n) return;
    R5900Ctx k = hle_cur->c;
    k.ram = hle_ram_of[0]; k.marks = hle_marks_at[0];
    for (int i = 0; i < n; i++) {
        const uint32_t who = moves[part][i].who, now = word(who + 60);
        if (word(who) != moves[part][i].kind || renewed[RAM(who) >> 8] >> (RAM(who) >> 3 & 31) & 1) { moves_gone++; continue; }      /* the game has taken it away meanwhile */
        k.r[29].d[0] = BLOCK_AT - 65536;                      /* as in leave_now(); not near it: the picture's part may be using to_game()'s */
        k.r[4].d[0] = who;
        if (now != moves[part][i].move) { memcpy(hle_ram + RAM(who + 60), &moves[part][i].move, 4); HLE_NOTE(hle_ram + RAM(who + 60), 4); }
        GUEST_FN(scar_moves)(&k);
        if (now != moves[part][i].move && word(who + 60) == moves[part][i].move) memcpy(hle_ram + RAM(who + 60), &now, 4);
        moves_told++;
    }
}
HLE_FN(scar_groups_leave)
{
    if (anew && put_later && waiting && !hle_side() && n_leaves < 256) {
        leaves[n_leaves].groups = ARG(0); leaves[n_leaves++].thing = ARG(1);
        put_off++;
        return;
    }
    scar_beside_settle();
    GUEST_FN(scar_groups_leave)(c);
}
void GUEST_FN(scar_groups_enter)(R5900Ctx *c);                /* 004f5910: and it is put into them (a thing that is seen again) */
HLE_FN(scar_groups_enter) { scar_beside_settle(); GUEST_FN(scar_groups_enter)(c); }
void GUEST_FN(scar_drawn_anew)(R5900Ctx *c);
HLE_FN(scar_drawn_anew)
{
    if (hle_side()) { GUEST_FN(scar_drawn_anew)(c); return; }
    anew = 1; GUEST_FN(scar_drawn_anew)(c); anew = 0;
}
void GUEST_FN(scar_drawn_end)(R5900Ctx *c);                   /* 004fc5e0: the thing ends. It leaves the groups if the game's side knows that it is in them: not if that is
                                                                 put off, nor if the picture being made put it there */
HLE_FN(scar_drawn_end)
{
    if (waiting && !hle_side()) {
        const uint32_t a = ARG(0) & (HLE_RAM_SIZE - 1);
        int known = a - RAM(c->r[29].w[0]) < 4096 || renewed[a >> 8] >> (a >> 3 & 31) & 1;      /* one of a moment, on the stack; or made after the picture began */
        for (int i = 0; i < n_leaves; i++) if ((leaves[i].thing & (HLE_RAM_SIZE - 1)) == a) known = 0;
        if (!known) scar_beside_settle();
    }
    GUEST_FN(scar_drawn_end)(c);
}
/* 006b7e70(texture): what it has of the GS's memory goes back, to the lists the picture's part loads its textures by */
void GUEST_FN(scar_texture_ends)(R5900Ctx *c);
HLE_FN(scar_texture_ends) { scar_beside_settle(); GUEST_FN(scar_texture_ends)(c); }
static void heaps_even(R5900Ctx *c)                           /* between two jobs */
{
    const uint64_t late = late_time;
    late_time = 0;
    if (late) hle_time_charge(late);
    renewed_none();
    for (int k = 0; k < freeds; k++) piece_give(freed[k]);
    freeds = 0;
    late_gives(c);
}

/* in the city or the mansion, no loading and no movie, for a while */
#define CAMERA 0x8123B8u
static int ready(void)
{
    static uint64_t from;
    float at[3];
    memcpy(at, hle_ram + CAMERA, sizeof at);
    if (!scar_budget_playing() || (at[0] == 0 && at[2] == 0)) from = hle_frame;
    return hle_frame - from > 10;
}

/* What is seen (004ecf40): 4 ms of the game's time in the city. With --beside-seen 1 the picture's side does it before it draws, in its own memory; the game goes on
   with what comes first in its next step (the sound, the map) and takes the results before the people and the cars move (seen_back()). The list of what goes (004f2e20) and the
   marks (0044e210) stay the game's: they give memory and textures back that a street which arrives waits for. They come before it then: what it adds to that list
   goes one picture later. The picture itself is the same (SCAR_PAIR) */
static int plain(R5900Ctx *c)                                 /* the usual frame: no picture for the pause, no photo, nothing made for the first time */
{
    const uint32_t gp = c->r[28].w[0], m = HLE_RAM_SIZE - 1;
    return hle_ram[(gp - 26484) & m] && !hle_ram[(gp - 17220) & m] && word(gp - 22956) && ARG(2) != 128;
}

void scar_beside_spent(double ms[3]) { ms[0] = took[2] * 1e3; ms[1] = took[4] * 1e3; ms[2] = took[3] * 1e3; }
static void now_log(void)                                     /* the last 512 pictures */
{
    static double old[13];
    static uint64_t old_settles, old_whole, old_early, old_late;
    double d[13];
    for (int k = 0; k < 13; k++) { d[k] = 1e3 * (took[k] - old[k]) / 512; old[k] = took[k]; }
    LOG("BESIDE now, ms each: the game %.2f, its part of the picture %.2f, the picture %.2f, copies %.2f and %.2f beside, waiting for the picture %.2f (%.2f of it for what is seen); %u waited for before their time; at most %d words back, %d pieces of memory\n",
        d[0], d[1], d[2], d[3], d[5], d[4], d[12], (unsigned)(settles - old_settles), writes_most, most);
    if (own2) LOG("BESIDE now, the hands: what is seen %.2f, the first %.2f, the second %.2f, the first waits %.2f; %u without a cut, %u with the early one, %u with the late; the second begins %.2f late, %.2f for its memory\n", d[8], d[6], d[9], d[7], (unsigned)(whole - old_whole), (unsigned)(cuts[EARLY] - old_early), (unsigned)(cuts[LATE] - old_late), d[10], d[11]);
    old_settles = settles; old_whole = whole; old_early = cuts[EARLY]; old_late = cuts[LATE];
#ifdef __vita__
    /* what each thread had of its core: with the times above it tells work from waiting for a core */
    static const char *const name[WORKERS] = {"the game", "first hand", "second hand", "helper", "lists", "ahead"};
    static uint64_t ran[WORKERS];
    char line[200]; int n = 0;
    worker[0] = sceKernelGetThreadId();
    for (int k = 0; k < WORKERS; k++) {
        SceKernelThreadInfo t;
        memset(&t, 0, sizeof t);
        t.size = sizeof t;
        if (worker[k] <= 0 || sceKernelGetThreadInfo(worker[k], &t) < 0) continue;
        n += snprintf(line + n, sizeof line - n, ", %s %.2f", name[k], ((uint64_t)t.runClocks - ran[k]) / 512e3);
        ran[k] = t.runClocks;
    }
    if (n) LOG("BESIDE now, ms of a core each: %s\n", line + 2);
#endif
}

void GUEST_FN(scar_beside_picture)(R5900Ctx *c);
HLE_FN(scar_beside_picture)
{
    if (!scar_beside || !ready() || !plain(c)) { give_back(); if (scar_beside && jobs) heaps_even(c); GUEST_FN(scar_beside_picture)(c); return; }
    if (!ready_up()) { GUEST_FN(scar_beside_picture)(c); return; }
    double t = hle_host_seconds();
    if (waiting) took[0] += t - since;
    phase(0);
    give_back();
    t = hle_host_seconds();
    heaps_even(c);
    took[3] += hle_host_seconds() - t;
    if (jobs) scar_engine_between(c);
#ifdef SCAR_TEST_HASH
    {   /* SCAR_RAM=file: after each picture the sum of every 4 KB; SCAR_RAM_AT=blank: all the memory then, in file.ram */
        static FILE *f; static int no_;
        const char *q = getenv("SCAR_RAM");
        if (!f && !no_ && (!q || !(f = fopen(q, "wb")))) no_ = 1;
        if (f) {
            uint32_t line[8194] = {(uint32_t)hle_frame, (uint32_t)jobs};
            for (uint32_t k = 0; k < 8192; k++) { uint64_t h = 1; for (uint32_t i = 0; i < 512; i++) { uint64_t v; memcpy(&v, hle_ram + 4096 * k + 8 * i, 8); h = (h ^ v) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; } line[2 + k] = (uint32_t)h; }
            fwrite(line, sizeof line, 1, f); fflush(f);
            const char *w = getenv("SCAR_RAM_AT");
            if (w && hle_frame == (uint64_t)atoll(w)) { char n[300]; snprintf(n, sizeof n, "%s.ram", q); FILE *g = fopen(n, "wb"); if (g) { fwrite(hle_ram, HLE_RAM_SIZE, 1, g); fclose(g); } }
        }
    }
#endif

    const R5900Ctx keep = *c;
#ifdef SCAR_TEST_HASH
    if (seen_first) pair_whole(c);
#endif
    t = hle_host_seconds();
    if (seen_first) { part(c, OF_GAME); *c = keep; took[1] += hle_host_seconds() - t; t = hle_host_seconds(); }
    n_moved[0] = seen_first && help ? noted_by_two(hle_marks_of, moved[0]) : noted(hle_marks_of, moved[0]);
    if (!jobs) { memcpy(own, hle_ram, HLE_RAM_SIZE); memcpy(was, hle_ram, HLE_RAM_SIZE); if (own2) memcpy(own2, hle_ram, HLE_RAM_SIZE); n_moved[0] = 0; LOG("BESIDE: stack at %08x\n", c->r[29].w[0]); }
    took[3] += hle_host_seconds() - t; t = hle_host_seconds();
    pile_new(moved[0], n_moved[0], 0);
    up(&go);
    const uint32_t no = piles;
    stack_top = (c->r[29].w[0] - 480) & (HLE_RAM_SIZE - 1);      /* what 004f2810 takes of it */
    if (!seen_first) {
        part(c, OF_GAME);
        *c = keep;
        took[1] += hle_host_seconds() - t; t = hle_host_seconds();
        n_moved[1] = noted(hle_marks_of, moved[1]);
        pile_work(no, GAME);
        pile_done();
        pile_new(moved[1], n_moved[1], 0);
        up(&go);
    }
    pile_work(piles, GAME);
    all_moved += n_moved[0] + n_moved[1];
    all_late += n_moved[1];
    ends_out();
    pile_done();
    check(0);
    took[3] += hle_host_seconds() - t; t = hle_host_seconds();
    pic_clock = word(CLOCK_AT(c));
    picture_start(c, ARG(1));
#ifdef SCAR_TEST_HASH
    if (getenv("SCAR_SEEN_NOW")) seen_back();
#endif
    since = hle_host_seconds();
    phase(1);
    if (jobs % 512 == 511) now_log();
    scar_ahead(0, 0);
    if (!jobs++) LOG("BESIDE: from blank %llu\n", (unsigned long long)hle_frame);

    *c = keep;
}

void scar_beside_report(void)
{
    if (waiting && !hle_side()) { down(&done); up(&done); }
    if (!jobs) return;
    scar_ahead_report();
    LOG("BESIDE: %llu pictures; words given back %.1f each, changed by both %.1f, in memory that is no longer the same %.1f, lost to the game's own %.1f\n", (unsigned long long)jobs, (double)given / jobs, (double)both / jobs, (double)gone / jobs, (double)lost / jobs);
    LOG("BESIDE: blocks of 256 bytes given to the picture %.0f each (%.0f late), marked by the picture %.0f\n", (double)all_moved / jobs, (double)all_late / jobs, (double)all_marked / jobs);
    LOG("BESIDE: ms each: the game %.3f, its part of the picture %.3f, the picture %.3f, copies %.3f and %.3f beside, waiting for the picture %.3f (%llu times because of the hardware)\n", 1e3 * took[0] / jobs, 1e3 * took[1] / jobs, 1e3 * took[2] / jobs, 1e3 * took[3] / jobs, 1e3 * took[5] / jobs, 1e3 * took[4] / jobs, (unsigned long long)settles);
    if (own2) {
        LOG("BESIDE: halves, ms each: the first %.3f, the wait for the second %.3f; %llu pictures without a cut; words changed by both %.1f; given back twice %llu\n", 1e3 * took[6] / jobs, 1e3 * took[7] / jobs,
            (unsigned long long)whole, (double)(clashes[1] + clashes[2]) / jobs, (unsigned long long)twice);
        for (int n = 0; n < 24; n++) {
            uint32_t best = 0;
            for (uint32_t p = 1; p < HLE_RAM_SIZE >> 12; p++) if (clash_pages[p] > clash_pages[best]) best = p;
            if (!clash_pages[best]) break;
            LOG("BESIDE: both halves change %07x: %.2f\n", (unsigned)best << 12, (double)clash_pages[best] / jobs);
            clash_pages[best] = 0;
        }
    }
    for (int n = 0; n < 24; n++) {
        uint32_t best = 0;
        for (uint32_t p = 1; p < HLE_RAM_SIZE >> 12; p++) if (lost_pages[p] > lost_pages[best]) best = p;
        if (!lost_pages[best]) break;
        LOG("BESIDE: lost in %07x: %.2f\n", (unsigned)best << 12, (double)lost_pages[best] / jobs);
        lost_pages[best] = 0;
    }
    if (seen_first) LOG("BESIDE: what is seen %.3f ms, %llu things from the game's heaps\n", 1e3 * took[8] / jobs, (unsigned long long)kept);
    LOG("BESIDE: %llu moves told after the picture, %llu of things that were gone; %llu pages of texts and signs looked through again, %llu marks of the map moved to the front\n", (unsigned long long)moves_told, (unsigned long long)moves_gone, (unsigned long long)pages_anew, (unsigned long long)marks_moved);
    LOG("BESIDE: %llu things left the groups after the picture; %llu taken by both hands\n", (unsigned long long)put_off, (unsigned long long)early_kept);
    LOG("BESIDE: memory taken %llu times, no room %llu, odd %llu, at most %d pieces and %u bytes, %d left\n", (unsigned long long)taken, (unsigned long long)missed, (unsigned long long)odd, most, (unsigned)reach, pieces_of[0] + pieces_of[1]);
}

#ifdef __vita__
/* The GPU's context has one user at a time. The game's thread shows the pictures (PS2RC, every second blank) while the picture's thread may be giving the next list
   out (scar_draw_gxm.c): each holds this meanwhile. The same thread may take it again */
static SceUID gpu = -1;
void scar_beside_gpu(int take)
{
    if (!scar_beside) return;
    if (gpu < 0) gpu = sceKernelCreateMutex("scar_beside_gpu", SCE_KERNEL_MUTEX_ATTR_RECURSIVE, 0, NULL);      /* from the first picture shown, before there is another thread */
    if (gpu < 0) return;
    if (take) sceKernelLockMutex(gpu, 1, NULL);
    else sceKernelUnlockMutex(gpu, 1);
}
int scar_beside_gpu_free(void)                                /* 1: nobody had it; now it is the caller's, until scar_beside_gpu(0) */
{
    return gpu >= 0 && sceKernelTryLockMutex(gpu, 1) >= 0;
}
#endif
#endif
