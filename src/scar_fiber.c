/* scar_fiber.c - see scar_fiber.h.
 *
 * The guest switches fibers with setjmp / longjmp and by loading sp (00762c70). Translated functions keep state on the
 * host stack, so each guest fiber needs a host stack of its own: Switch is replaced as a whole, with the core's
 * context switch (hle_plat_ctx_*, the one its guest threads use on the PC and on the Vita).
 *
 * Guest objects:
 *   fiber   +0 function, +4 argument, +8 thread, +0x14 stack size, +0x18 stack, +0x20 jmp_buf, +0xf0 not started yet
 *   thread  +0 next, +0x10 its own (main) fiber, +0x110 current fiber, +0x128 kernel thread id
 * A thread's main fiber runs on the thread's host stack. Any other fiber gets a host stack at its first Switch, kept
 * until the fiber object is destroyed (or started again), then reused.
 *
 * What a guest Switch keeps: s0-s7, fp, sp, ra (setjmp), f20-f31 (here all twelve), and gp (one value for the whole
 * program). The jmp_buf is not written: only Switch uses it. A fiber belongs to the guest thread that started it: its
 * translated code holds that thread's register context, so another thread switching to it stops the run with a message.
 *
 * Written against the interfaces of PS2RC (SandstoneDev, PS2RC licence; the Vita tree by Handsome-B). */
#include <stdlib.h>
#include "hle.h"
#include "hle_prof.h"
#include "scar_fiber.h"
#include "scar_tag.h"

#define FIBER_ENTRY 0x00762BE0u                /* runs function(argument) of the thread's current fiber */
#define FN_LOCK     0x00762CF0u
#define FN_UNLOCK   0x00762DA0u
#define FN_EINTR    0x00736BB8u
#define THREAD_LOCK 0x00844980u
#define GP_THREADS  (-11460)                   /* gp-relative: head of the thread object list */

#ifdef HLE_VITA
#define FIBER_STACK (128u * 1024u)
#else
#define FIBER_STACK (8u << 20)
#endif

typedef struct Coro {
    uint32_t key;                              /* guest fiber object; 0: none */
    HleThread *owner;
    int running;                               /* the owner executes on it now */
    void *stack;                               /* NULL: the owner's own host stack */
    hle_hostctx ctx;
} Coro;

static Coro **coro;                            /* every record ever made; the pointers stay valid */
static int ncoro, cap;
static void **pool;                            /* host stacks nobody uses */
static int npool, pool_cap, nstacks;
static uint64_t n_switch, n_start, n_self, n_destroy, n_restart;

static void *grow(void *p, int *n, size_t size)
{
    *n = *n ? 2 * *n : 32;
    p = realloc(p, (size_t)*n * size);
    if (!p) hle_die(NULL, "fibers: out of memory");
    return p;
}

static Coro *find(uint32_t key)
{
    for (int i = 0; i < ncoro; i++) if (coro[i]->key == key) return coro[i];
    return NULL;
}

static Coro *make(uint32_t key)
{
    Coro *f = find(0);
    if (!f) {
        if (ncoro == cap) coro = grow(coro, &cap, sizeof *coro);
        f = calloc(1, sizeof *f);
        if (!f) hle_die(NULL, "fibers: out of memory");
        coro[ncoro++] = f;
    }
    f->key = key;
    f->owner = hle_cur;
    f->running = 0;
    f->stack = NULL;
    return f;
}

/* a destroyed fiber its thread still runs on: the record stays until the thread leaves it */
#define DOOMED 1u

static void release(Coro *f)
{
    if (f->stack) {
        if (npool == pool_cap) pool = grow(pool, &pool_cap, sizeof *pool);
        pool[npool++] = f->stack;
        f->stack = NULL;
    }
    f->running = 0;
    f->key = 0;
}

static void coro_main(void)
{
    R5900Ctx *c = &hle_cur->c;
#ifdef SCAR_TAGS
    scar_tag_new();
#endif
    for (;;) {
        rc_dispatch(c, FIBER_ENTRY);
        /* the guest entered FIBER_ENTRY with ra = FIBER_ENTRY and sp = the top of the stack: when the fiber's function
           returns, it runs again */
        if (n_restart++ == 0) LOG("fibers: a fiber function returned (current fiber of thread %d) - it starts again, "
                                  "as in the game's own code\n", hle_cur->id);
        c->r[31].d[0] = FIBER_ENTRY;
    }
}

HLE_FN(scar_fiber_switch)
{
    const uint32_t to = ARG(0);
    if (hle_in_intr || c != &hle_cur->c) hle_die(c, "fiber switch to %08x from an interrupt handler", to);
    HleThread *me = hle_cur;
    R5900CSave cs;
    rt_cs_save(c, &cs);
    const R5900Reg128 gp = c->r[28], sp = c->r[29], ra = c->r[31];

    hle_call(c, FN_LOCK, 1, THREAD_LOCK);
    uint32_t t = gw((uint32_t)gp.d[0] + (uint32_t)GP_THREADS);
    while (t && gw(t + 0x128) != (uint32_t)me->id) t = gw(t);
    hle_call(c, FN_UNLOCK, 1, THREAD_LOCK);
    if (!t) hle_die(c, "fiber switch to %08x: thread %d has no thread object", to, me->id);
    const uint32_t cur = gw(t + 0x110);
    if (!to || !cur) hle_die(c, "fiber switch %08x -> %08x in thread %d", cur, to, me->id);

    const int fresh = gb(to + 0xF0) != 0;
    if (to == cur) {
        if (fresh) hle_die(c, "fiber %08x restarts itself: not supported", to);
        n_self++;
        hle_call(c, FN_EINTR, 0);
        c->r[31] = ra;
        return;
    }

    /* where this thread is now */
    Coro *from = NULL;
    for (int i = 0; i < ncoro && !from; i++)
        if (coro[i]->running && coro[i]->owner == me && coro[i]->key == DOOMED) from = coro[i];
    if (!from) from = find(cur);
    if (from && from->stack && !(from->running && from->owner == me))
        hle_die(c, "fiber %08x is current in thread %d but its coroutine is not the one running", cur, me->id);
    if (!from) from = make(cur);
    from->owner = me;
    from->running = 1;                         /* (keeps make() / find() below off it) */

    Coro *f = find(to);
    if (fresh) {
        if (f && f->running && f->owner->status != TS_DORMANT && f->owner->status != TS_FREE)
            hle_die(c, "fiber %08x starts again while thread %d runs on it", to, f->owner->id);
        if (f) release(f);
        f = make(to);
        if (npool) f->stack = pool[--npool];
        else {
            f->stack = hle_plat_stack_alloc(FIBER_STACK);
            if (!f->stack) hle_die(c, "no memory for the host stack of fiber %08x (%d in use)", to, nstacks);
            nstacks++;
        }
        hle_plat_ctx_make(&f->ctx, f->stack, FIBER_STACK, coro_main);
        n_start++;
    } else if (!f) {
        hle_die(c, "fiber %08x (thread %d) never ran, but is marked as started", to, me->id);
    } else if (f->owner != me) {
        hle_die(c, "fiber %08x of thread %d resumed by thread %d: not supported", to, f->owner->id, me->id);
    } else if (f->running) {
        hle_die(c, "fiber %08x is already running in thread %d", to, me->id);
    }

    sw_(t + 0x110, to);
    me->intr_disabled = 1;                     /* the guest's DIntr; EIntr below or in FIBER_ENTRY */
    if (fresh) {
        sb_(to + 0xF0, 0);
        c->r[29].d[0] = (uint64_t)(int64_t)(int32_t)(gw(to + 0x18) + gw(to + 0x14));
        c->r[31].d[0] = FIBER_ENTRY;
    }
    f->running = 1;
    from->running = 0;
    /* a destroyed fiber is left for good: its stack may go to the next fiber started, which happens after the swap */
    if (from->key == DOOMED) release(from);
    n_switch++;
    const uint16_t zone = hle_pz_game;
    hle_pz_game = 0;
#ifdef SCAR_TAGS
    uint32_t *tag = scar_tag;
#endif
    hle_plat_ctx_swap(&from->ctx, &f->ctx);
#ifdef SCAR_TAGS
    scar_tag = tag;
#endif
    hle_pz_game = zone;

    /* somebody switched back */
    rt_cs_restore(c, &cs);
    c->r[28] = gp;
    c->r[29] = sp;
    hle_call(c, FN_EINTR, 0);
    c->r[31] = ra;
}

void GUEST_FN(scar_fiber_destroy)(R5900Ctx *c);
HLE_FN(scar_fiber_destroy)
{
    Coro *f = find(ARG(0));
    if (f) {
        n_destroy++;
        if (f->running && f->stack && f->owner->status != TS_DORMANT && f->owner->status != TS_FREE) f->key = DOOMED;
        else release(f);
    }
    GUEST_FN(scar_fiber_destroy)(c);
}

void scar_fiber_init(void)
{
    if (!HLE_BOUND(scar_fiber_switch) || !HLE_BOUND(scar_fiber_destroy))
        LOG("fibers: scar_fiber_switch / scar_fiber_destroy are not in hooks.def - fibers will not work\n");
}

void scar_fiber_report(void)
{
    size_t top = 0;
    for (int i = 0; i < ncoro; i++)
        if (coro[i]->stack) { size_t u = hle_plat_stack_used(coro[i]->stack, FIBER_STACK); if (u > top) top = u; }
    for (int i = 0; i < npool; i++) { size_t u = hle_plat_stack_used(pool[i], FIBER_STACK); if (u > top) top = u; }
    LOG("fibers: %llu switches (%llu to the fiber itself), %llu started, %llu destroyed, %llu functions returned; %d host "
        "stacks of %u KB (%d idle), at most %u KB used\n", (unsigned long long)n_switch, (unsigned long long)n_self,
        (unsigned long long)n_start, (unsigned long long)n_destroy, (unsigned long long)n_restart, nstacks,
        FIBER_STACK >> 10, npool, (unsigned)(top >> 10));
}