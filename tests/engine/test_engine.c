/* test_engine.c - see run_tests.py. The guest's main thread runs t_main; "guest" functions written in C sit at
   addresses of their own (hle_extra_fns). The fiber constructor, destructor, start function, lock and the MFIFO
   functions are the game's, translated. */
#include <stdlib.h>
#include <time.h>
#include <ucontext.h>
#include <sys/mman.h>
#include "hle.h"
#include "hle_prof.h"
#include "scar_engine.h"
#include "scar_fiber.h"
#include "vi_names.h"

void scar_draw_frame(void) {}
void scar_ab_frame(void) {}
void scar_p3d_frame(void) {}                                 /* the draw recorder hooks game functions the tests do not have */

/* ------------------------------------------------------------------ a small platform */
/* (the core's weak references that the PC linker wants defined) */
uint64_t hle_hitch_mesh_us;
void hle_pack_vcallms(R5900Ctx *c, uint32_t pc, uint32_t a) { (void)a; hle_die(c, "vcallms at %08x", pc); }
static int quiet;
double hle_host_seconds(void) { return (double)clock() / CLOCKS_PER_SEC; }
void hle_plat_pace(uint64_t v) { (void)v; }
uint64_t hle_plat_pace_now_us(void) { return 0; }
void hle_plat_pace_adjust(int64_t us) { (void)us; }
void hle_plat_log_write(const char *s, size_t n) { if (!quiet) fwrite(s, 1, n, stdout); }
void hle_plat_log_flush(void) { fflush(stdout); }
void hle_plat_milestone(const char *l) { (void)l; }
void hle_plat_result_line(const char *l) { (void)l; }
int hle_plat_shot(const char *t, char *w, unsigned n) { (void)t; (void)w; (void)n; return -1; }
int hle_plat_open(const char *p) { (void)p; return -1; }
int64_t hle_plat_pread(int h, uint64_t o, void *d, uint32_t n) { (void)h; (void)o; (void)d; (void)n; return -1; }
int64_t hle_plat_size(int h) { (void)h; return -1; }
const char *hle_plat_disc_root(void) { return ""; }
static uint16_t pad_now;
uint16_t hle_plat_pad_read(uint8_t st[4]) { st[0] = 0x11; st[1] = 0x22; st[2] = 0x33; st[3] = 0x44; return pad_now; }
void hle_plat_backtrace(void) {}
void hle_plat_note_mmio(void *ra, uint32_t a) { (void)ra; (void)a; }
void hle_plat_exit(int code) { fflush(stdout); _exit(code); }
const char *hle_plat_fn_name(void *p) { (void)p; return NULL; }
int hle_plat_hw_totals(uint64_t t[20], uint64_t *us) { (void)t; (void)us; return 0; }
int hle_plat_hw_door(uint32_t r[20]) { (void)r; return 0; }
void *hle_plat_prof_alloc(size_t n) { return malloc(n); }
int hle_plat_write_file(const char *n, const void *d, size_t s) { (void)n; (void)d; (void)s; return -1; }
void *hle_plat_big_alloc(size_t n) { return calloc(1, n); }
/* the context functions as in hle/host/hle_host.c */
void *hle_plat_stack_alloc(size_t size)
{
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}
size_t hle_plat_stack_used(void *s, size_t n) { (void)s; (void)n; return 0; }
void hle_plat_ctx_make(hle_hostctx *x, void *stack, size_t size, void (*fn)(void))
{
    getcontext(x);
    x->uc_stack.ss_sp = stack;
    x->uc_stack.ss_size = size;
    x->uc_link = NULL;
    makecontext(x, fn, 0);
}
void hle_plat_ctx_swap(hle_hostctx *a, hle_hostctx *b) { swapcontext(a, b); }

/* ------------------------------------------------------------------ checks */
static int nfail, nok;
#define CHECK(x) do { if (x) nok++; else if (nfail++ < 40) printf("  FAIL %s:%d: %s\n", __func__, __LINE__, #x); } while (0)
#define CHECK_EQ(a, b) do { long long a_ = (long long)(a), b_ = (long long)(b); if (a_ == b_) nok++; \
    else if (nfail++ < 40) printf("  FAIL %s:%d: %s = %llx, expected %llx\n", __func__, __LINE__, #a, a_, b_); } while (0)
static int fail0;
#define SECTION(name) do { printf("%s\n", name); fail0 = nfail; } while (0)
#define DONE() printf("  %s\n", nfail == fail0 ? "ok" : "FAILED")

/* ------------------------------------------------------------------ fibers */
enum { GP = 0x80E170, F_SWITCH = 0x762AB0, F_CTOR = 0x762910, F_DTOR = 0x762A40, LOCK = 0x844980 };
enum { A_MAIN = 0x100000, A_LOOP = 0x100100, A_NEST = 0x100200, A_RET = 0x100300, A_THREAD2 = 0x100400, A_T2FIB = 0x100500,
       A_ALARM = 0x100600, A_ALARM2 = 0x100700, A_SUICIDE = 0x100800, A_VBL = 0x100900, A_NEVER = 0x100A00 };
#define T1 0x500000u                       /* thread objects */
#define T2 0x500200u
#define FIB(n) (0x510000u + 0x200u * (n))  /* fiber objects */
#define STK(n) (0x600000u + 0x4000u * (n))

static void thread_object(uint32_t t, int id)
{
    memset(hle_ram + t, 0, 0x130);
    sw_(t + 0x18, t);
    sw_(t + 0x110, t + 0x10);
    sw_(t + 0x114, t + 0x10);
    sw_(t + 0x118, t + 0x10);
    sw_(t + 0x128, (uint32_t)id);
    sw_(t, gw(GP - 11460));
    sw_(GP - 11460, t);
}
static void fiber_new(R5900Ctx *c, uint32_t f, uint32_t fn, uint32_t arg, int k)
{
    memset(hle_ram + f, 0xA5, 0x100);
    hle_call(c, F_CTOR, 6, f, fn, arg, STK(k), 0x2000, 0);
}
static void sw_to(R5900Ctx *c, uint32_t f) { hle_call(c, F_SWITCH, 1, f); }

static void put_saved(R5900Ctx *c, uint32_t seed)
{
    for (int i = 0; i < 8; i++) { c->r[16 + i].d[0] = seed * 1000003ull + i; c->r[16 + i].d[1] = ~(uint64_t)seed - i; }
    c->r[30].d[0] = seed ^ 0x5555;
    for (int i = 0; i < 12; i++) c->fpr[20 + i].u = seed + 77 * i;
}
static int saved_ok(R5900Ctx *c, uint32_t seed)
{
    for (int i = 0; i < 8; i++)
        if (c->r[16 + i].d[0] != seed * 1000003ull + i || c->r[16 + i].d[1] != ~(uint64_t)seed - i) return 0;
    for (int i = 0; i < 12; i++) if (c->fpr[20 + i].u != seed + 77 * i) return 0;
    return c->r[30].d[0] == (seed ^ 0x5555) && (uint32_t)c->r[28].d[0] == GP;
}

static uint64_t rounds[8];
static uint32_t loop_sp[8];
static void g_loop(R5900Ctx *c)            /* a script fiber: work, back to the main fiber, for ever */
{
    uint32_t k = ARG(0);
    volatile uint32_t local[64];
    for (int i = 0; i < 64; i++) local[i] = k * 100 + i;
    loop_sp[k] = (uint32_t)c->r[29].d[0];
    for (uint64_t n = 0;; n++) {
        rounds[k]++;
        put_saved(c, 0x10000 * (k + 1) + (uint32_t)n);
        sw_to(c, T1 + 0x10);
        if (!saved_ok(c, 0x10000 * (k + 1) + (uint32_t)n) || (uint32_t)c->r[29].d[0] != loop_sp[k]) CHECK(!"registers of a resumed fiber");
        for (int i = 0; i < 64; i++) if (local[i] != k * 100 + i) CHECK(!"host locals of a resumed fiber");
    }
}
static int depth_max;
static uint32_t trail[64];
static int ntrail;
static void nest(R5900Ctx *c, uint32_t k, int d)
{
    volatile char pad[1000];
    pad[0] = (char)d; pad[999] = (char)k;
    if (d > depth_max) depth_max = d;
    if (d < 200) { nest(c, k, d + 1); CHECK(pad[0] == (char)d && pad[999] == (char)k); return; }
    trail[ntrail++] = k;
    if (k < 4) sw_to(c, FIB(k + 1));       /* deeper: the next fiber */
    else sw_to(c, T1 + 0x10);              /* the last: out to the main one */
    trail[ntrail++] = 100 + k;
}
static void g_nest(R5900Ctx *c)
{
    uint32_t k = ARG(0);
    nest(c, k, 0);
    sw_to(c, k ? FIB(k - 1) : T1 + 0x10);  /* unwinding: each to the one before */
    CHECK(!"left fiber resumed");
}
static int ret_runs;
static void g_ret(R5900Ctx *c) { ret_runs++; CHECK_EQ(ARG(0), 42); sw_to(c, T1 + 0x10); }
static void g_suicide(R5900Ctx *c)
{
    hle_call(c, F_DTOR, 1, gw(T1 + 0x110));
    sw_to(c, T1 + 0x10);
    CHECK(!"destroyed fiber resumed");
}
static int sema_go, sema_back;
static uint32_t t2_log[8];
static int nt2, t2_done;
static void g_t2fib(R5900Ctx *c)           /* a fiber of the second thread: waits inside the kernel */
{
    const uint32_t k = ARG(0);
    for (;;) {
        hle_sema_wait(sema_go);
        t2_log[nt2++ & 7] = 1000 + k;
        CHECK_EQ(hle_cur->id, gw(T2 + 0x128));
        sw_to(c, T2 + 0x10);
    }
}
static void g_thread2(R5900Ctx *c)
{
    thread_object(T2, hle_cur->id);
    fiber_new(c, FIB(6), A_T2FIB, 6, 6);
    fiber_new(c, FIB(7), A_T2FIB, 7, 7);
    for (int i = 0; i < 100; i++) {
        put_saved(c, 0x7000 + i);
        sw_to(c, FIB(6 + (i & 1)));
        CHECK(saved_ok(c, 0x7000 + i));
        hle_sema_signal(sema_back);
    }
    t2_done = 1;
}
static int vblanks_in_fiber;
static void g_vbl(R5900Ctx *c) { if (gw(T1 + 0x110) != T1 + 0x10) vblanks_in_fiber++; RET(0); }

static void t_fibers(R5900Ctx *c)
{
    SECTION("fibers");
    sw_(LOCK, (uint32_t)hle_sema_create(0, 1, 0, 0));
    sw_(LOCK + 4, 0xFFFFFFFFu);
    thread_object(T1, hle_cur->id);
    /* many switches, five fibers in turn, vertical blanks arriving inside them */
    int h = hle_add_intc_handler(2, A_VBL, 0, 0, GP);
    hle_intc_mask |= 1u << 2;
    for (int k = 0; k < 5; k++) fiber_new(c, FIB(k), A_LOOP, k, k);
    uint32_t sp = (uint32_t)c->r[29].d[0];
    double t0 = hle_host_seconds();
    enum { N = 200000 };
    for (int i = 0; i < N; i++) {
        put_saved(c, i);
        c->r[31].d[0] = 0x1234;
        sw_to(c, FIB(i % 5));
        if (!saved_ok(c, i) || (uint32_t)c->r[29].d[0] != sp || c->r[31].d[0] != 0x1234) { CHECK(!"registers of the main fiber"); break; }
    }
    printf("  %d switches in %.2f s, %d vertical blanks inside fibers\n", 2 * N, hle_host_seconds() - t0, vblanks_in_fiber);
    for (int k = 0; k < 5; k++) {
        CHECK_EQ(rounds[k], N / 5);
        CHECK_EQ(gb(FIB(k) + 0xF0), 0);
        CHECK_EQ(loop_sp[k], STK(k) + 0x2000 - 48);        /* below 00762be0's frame */
    }
    CHECK(vblanks_in_fiber > 0);
    CHECK_EQ(gw(T1 + 0x110), T1 + 0x10);
    CHECK_EQ(hle_cur->intr_disabled, 0);
    hle_remove_intc_handler(2, h);
    hle_intc_mask &= ~(1u << 2);
    sw_to(c, T1 + 0x10);                                   /* to itself */
    for (int k = 0; k < 5; k++) hle_call(c, F_DTOR, 1, FIB(k));
    CHECK_EQ(gw(T1 + 0x118), T1 + 0x10);                   /* the game's list: only the main fiber is left */
    /* nesting, 200 host frames deep in each */
    for (int k = 0; k < 5; k++) fiber_new(c, FIB(k), A_NEST, k, k);
    sw_to(c, FIB(0));
    trail[ntrail++] = 50;
    sw_to(c, FIB(4));
    static const uint32_t want[] = {0, 1, 2, 3, 4, 50, 104, 103, 102, 101, 100};
    CHECK_EQ(ntrail, 11);
    for (int i = 0; i < 11; i++) CHECK_EQ(trail[i], want[i]);
    CHECK_EQ(depth_max, 200);
    for (int k = 0; k < 5; k++) hle_call(c, F_DTOR, 1, FIB(k));
    /* the function returns: it starts again; then the object is destroyed and built anew at the same address */
    fiber_new(c, FIB(0), A_RET, 42, 0);
    for (int i = 1; i <= 3; i++) { sw_to(c, FIB(0)); CHECK_EQ(ret_runs, i); }
    hle_call(c, F_DTOR, 1, FIB(0));
    for (int i = 0; i < 1000; i++) {
        fiber_new(c, FIB(0), A_RET, 42, 0);
        sw_to(c, FIB(0));
        if (i & 1) hle_call(c, F_DTOR, 1, FIB(0));         /* (else: built over the old one, no destructor) */
        else { sw_(T1 + 0x118, T1 + 0x10); sw_(T1 + 0x1C, 0); }
    }
    CHECK_EQ(ret_runs, 1003);
    fiber_new(c, FIB(1), A_SUICIDE, 0, 1);
    sw_to(c, FIB(1));
    /* a second guest thread with fibers of its own, blocking inside them */
    sema_go = hle_sema_create(0, 1000, 0, 0);
    sema_back = hle_sema_create(0, 1000, 0, 0);
    int id = hle_create_thread(A_THREAD2, 0x700000, 0x4000, GP, 1, 0, 0);
    hle_start_thread(id, 0);
    memset(rounds, 0, sizeof rounds);
    fiber_new(c, FIB(2), A_LOOP, 2, 2);
    for (int i = 0; i < 100; i++) {
        sw_to(c, FIB(2));
        hle_sema_signal(sema_go);
        hle_reschedule();
        hle_sema_wait(sema_back);
        if (nt2 != i + 1 || t2_log[i & 7] != 1006u + (i & 1)) { CHECK(!"order of the second thread's fibers"); break; }
    }
    hle_yield();
    CHECK_EQ(t2_done, 1);
    CHECK_EQ(rounds[2], 100);
    DONE();
}

/* ------------------------------------------------------------------ alarms */
static uint64_t alarm_t[8];
static int nalarm, alarm_id, never;
static uint32_t alarm_args[3];
static void g_alarm(R5900Ctx *c)           /* re-arms itself, as 007625b0 */
{
    alarm_args[0] = ARG(0); alarm_args[1] = ARG(1); alarm_args[2] = ARG(2);
    CHECK_EQ(ARG(0), alarm_id);
    alarm_t[nalarm++] = hle_vtime;
    if (nalarm < 5) alarm_id = (int)hle_call(c, 0x72D900, 3, 100, A_ALARM, 0xBEEF);
    int x = (int)hle_call(c, 0x72D900, 3, 10, A_NEVER, 0);
    CHECK(x > 0);
    CHECK_EQ((int)hle_call(c, 0x72D910, 1, x), 0);
    CHECK_EQ((int)hle_call(c, 0x72D910, 1, x), -1);
    RET(0);
}
static void g_never(R5900Ctx *c) { never++; RET(0); }
static void t_alarms(R5900Ctx *c)
{
    SECTION("alarms from interrupt handlers");
    uint64_t t0 = hle_vtime, h = EE_HZ / (hle_vblank_hz == 50 ? 15625 : 15734);
    c->r[3].d[0] = 252;                    /* SetAlarm */
    c->r[4].d[0] = 100; c->r[5].d[0] = A_ALARM; c->r[6].d[0] = 0xBEEF;
    rt_syscall(c, 0);
    alarm_id = (int)c->r[2].d[0];
    for (int i = 0; i < 200000 && nalarm < 5; i++) hle_safe_point(c, 1000);
    for (int i = 0; i < 20000; i++) hle_safe_point(c, 1000);
    CHECK_EQ(nalarm, 5);
    CHECK_EQ(never, 0);
    CHECK_EQ(alarm_args[1], 100);
    CHECK_EQ(alarm_args[2], 0xBEEF);
    for (int i = 0; i < nalarm; i++) {
        uint64_t d = alarm_t[i] - (i ? alarm_t[i - 1] : t0);
        CHECK(d >= 100 * h && d < 100 * h + 5000);
    }
    DONE();
}

/* ------------------------------------------------------------------ VU0 */
rc_fn tv0_rc_lookup(uint32_t a);
rc_fn tv4_rc_lookup(uint32_t a);
static uint8_t vu0mem[4096] __attribute__((aligned(16)));
static uint16_t vi_ref(int op, uint16_t a, uint16_t b)
{
    switch (op) {
    case 0: return a + b; case 1: return a - b; case 2: return a - 3; case 3: return a & b; case 4: return a | b;
    case 5: return 0; case 7: return b; default: return 0x7777;
    }
}
static void t_vu0(R5900Ctx *c)
{
    SECTION("VU0 integer instructions and the VU1 register window (v0 and v4)");
    static const uint16_t val[] = {0, 1, 2, 3, 0x7FFF, 0x8000, 0xFFFF, 0x1234, 0xFFFD};
    rt_vu0_mem = vu0mem;
    for (int v = 0; v < 2; v++) {
        rc_lookup_fn look = v ? tv4_rc_lookup : tv0_rc_lookup;
        for (int op = 0; op < 8; op++)
            for (int i = 0; i < 9; i++) for (int j = 0; j < 9; j++) {
                uint16_t want = vi_ref(op, val[i], val[j]);
                c->vu0.vi[0] = 0; c->vu0.vi[1] = val[i]; c->vu0.vi[2] = val[j]; c->vu0.vi[3] = 0x7777;
                look(0x1000 + 0x20 * op)(c);
                uint32_t got = c->vu0.vi[op == 5 ? 1 : 3];
                if (got != want) { printf("  %s(%x, %x) = %x, expected %x\n", vi_names[op], val[i], val[j], got, want); nfail++; }
                else nok++;
                CHECK(c->vu0.vi[0] == 0 && c->vu0.vi[2] == val[j] && (op == 5 || c->vu0.vi[1] == val[i]));
            }
        /* vsqi vf5, (vi1++): VU0 memory, then VU1's VI20 through the window */
        for (int k = 0; k < 4; k++) c->vu0.vf[5].w[k] = 0x3F000001u + k;
        memset(vu0mem, 0, sizeof vu0mem);
        memset(scar_vu1_window, 0, SCAR_VU1_WINDOW_BYTES);
        c->vu0.vi[1] = 0x105;
        look(0x1000 + 0x20 * 8)(c);
        CHECK(memcmp(vu0mem + 0x50, &c->vu0.vf[5], 16) == 0 && c->vu0.vi[1] == 0x106);
        c->vu0.vi[1] = 0x434;
        look(0x1000 + 0x20 * 8)(c);
        CHECK_EQ(SCAR_VU1_REGS->vi[SCAR_VI_R][0], 0x3F000001u);
        CHECK_EQ(c->vu0.vi[1], 0x435);
        CHECK(vu0mem[0x340] == 0);
        /* vlqi vf6, (vi1++): VU1's VF7 */
        for (int k = 0; k < 4; k++) SCAR_VU1_REGS->vf[7][k] = 0x40000000u + k;
        c->vu0.vi[1] = 0x407;
        look(0x1000 + 0x20 * 9)(c);
        CHECK(c->vu0.vf[6].w[0] == 0x40000000u && c->vu0.vf[6].w[3] == 0x40000003u && c->vu0.vi[1] == 0x408);
    }
    DONE();
}

/* ------------------------------------------------------------------ overlays */
static int ov_ran;
#define OV(n) static void ov##n##_code(R5900Ctx *c) { (void)c; ov_ran = n; } \
    rc_fn ov##n##_rc_lookup(uint32_t a) { return a == 0x845500 ? ov##n##_code : NULL; }
OV(6) OV(7) OV(8) OV(9) OV(10) OV(11)
static void t_overlays(R5900Ctx *c, const char *dir)
{
    SECTION("overlays 6..11 recognised by their headers");
    CHECK_EQ(rc_overlay_lo, 0x845480);
    CHECK(rc_overlay_hi <= 0x84EA80 && rc_overlay_hi > 0x84C000);
    CHECK_EQ(hle_overlay_resident(), 0);
    static const int order[] = {6, 7, 6, 8, 9, 10, 11, 6, 11};
    for (int i = 0; i < 9; i++) {
        char path[400];
        snprintf(path, sizeof path, "%s/ov%d.bin", dir, order[i]);
        FILE *f = fopen(path, "rb");
        if (!f) { printf("  cannot open %s\n", path); nfail++; return; }
        memset(hle_ram + 0x845480, 0, 0x9600);
        size_t n = fread(hle_ram + 0x845480, 1, 0x9600, f);
        fclose(f);
        CHECK(n > 0x4000);
        ov_ran = 0;
        rc_dispatch(c, 0x845500);
        CHECK_EQ(ov_ran, order[i]);
        CHECK_EQ(rc_overlay_current, order[i]);
        CHECK(0x845480 + n <= rc_overlay_hi);
    }
    memset(hle_ram + 0x845480, 0, 0x9600);
    CHECK_EQ(hle_overlay_resident(), 0);
    DONE();
}

/* ------------------------------------------------------------------ pad */
HLE_SCE(scePadRead);
HLE_SCE(scePadInfoPressMode);
static void t_pad(R5900Ctx *c)
{
    SECTION("pad data");
    pad_now = 0x4000 | 0x0010 | 0x0100 | 0x0008;           /* cross, up, L2, start */
    memset(hle_ram + 0x520000, 0xEE, 32);
    c->r[4].d[0] = 0; c->r[5].d[0] = 0; c->r[6].d[0] = 0x520000;
    HLE_CALL(scePadRead)(c);
    static const uint8_t want[20] = {0, 0x79, 0xE7, 0xBE, 0x11, 0x22, 0x33, 0x44,
                                     0, 0, 0xFF, 0, 0, 0, 0xFF, 0, 0, 0, 0xFF, 0};
    CHECK_EQ(c->r[2].d[0], 32);
    for (int i = 0; i < 20; i++) if (gb(0x520000 + i) != want[i]) { printf("  byte %d = %02x, expected %02x\n", i, gb(0x520000 + i), want[i]); nfail++; } else nok++;
    HLE_CALL(scePadInfoPressMode)(c);
    CHECK_EQ(c->r[2].d[0], 1);
    DONE();
}

/* ------------------------------------------------------------------ DMA while the DMAC is suspended */
static uint32_t gfx[256];
static int ngfx;
void hle_pack_gfx(int ch, const uint8_t *tag, const uint8_t *data, uint32_t n)
{
    (void)tag;
    for (uint32_t i = 0; ch == 1 && i < n && ngfx < 256; i++) memcpy(&gfx[ngfx++], data + 16 * i, 4);
}
#define WR(a, v) hle_mem_write(c, a, 4, v)
#define RD(a) ((uint32_t)hle_mem_read(c, a, 4))
static void qtag(uint32_t a, uint32_t id, uint32_t qwc, uint32_t addr) { sw_(a, id << 28 | qwc); sw_(a + 4, addr); sw_(a + 8, 0); sw_(a + 12, 0); }
static void t_dma(R5900Ctx *c)
{
    SECTION("DMA started while the DMAC is suspended");
    enum { OBJ = 0x530000, RING = 0x540000, RSIZE = 0x4000, STALE = 0x550000, FRESH = 0x550100, TAIL = 0x551000 };
    qtag(STALE, 7, 1, 0); sw_(STALE + 16, 0xBAD);
    qtag(FRESH, 7, 2, 0); sw_(FRESH + 16, 0x600D); sw_(FRESH + 32, 0x600E);
    /* plain chain: STR first, addresses after it, then the release */
    ngfx = 0;
    WR(0x10009030, STALE);
    hle_call(c, 0x632A80, 0);
    CHECK_EQ(RD(0x1000F520) >> 16 & 1, 1);
    WR(0x10009000, 0x145);
    CHECK_EQ(ngfx, 0);
    CHECK_EQ(RD(0x10009000) & 0x100, 0x100);
    WR(0x10009020, 0);
    WR(0x10009030, FRESH);
    hle_call(c, 0x632AF0, 0);
    CHECK_EQ(ngfx, 2);
    CHECK_EQ(gfx[0], 0x600D);
    CHECK_EQ(gfx[1], 0x600E);
    CHECK_EQ(RD(0x10009000) & 0x100, 0);
    /* STR set and cleared again while suspended: nothing starts */
    ngfx = 0;
    hle_call(c, 0x632A80, 0);
    WR(0x10009000, 0x145);
    WR(0x10009000, 0x045);
    hle_call(c, 0x632AF0, 0);
    CHECK_EQ(ngfx, 0);
    /* the game's MFIFO: on (00633020), two packets (00633180), the end of the frame (006332c0), and again */
    memset(hle_ram + OBJ, 0, 0x40);
    sw_(OBJ, RSIZE); sw_(OBJ + 4, RING);
    sw_(0x832550, 0x70002000); sw_(0x832554, 0x70003000);
    sw_(GP - 13980, TAIL);
    memset(hle_ram + TAIL, 0, 17 * 16);
    qtag(TAIL, 7, 16, 0);
    for (int i = 1; i <= 16; i++) sw_(TAIL + 16 * i, 0xE0 + i);
    WR(0x1000E040, RSIZE - 16);
    WR(0x1000E050, RING);
    hle_call(c, 0x633020, 2, OBJ, 1);
    CHECK_EQ(RD(0x10009000) & 0x100, 0x100);
    for (int frame = 0; frame < 40; frame++) {             /* (40 * 25 quadwords: around the ring) */
        ngfx = 0;
        for (int k = 0; k < 2; k++) {
            uint32_t spr = 0x1000;
            qtag(spr, 1, 3, 0);
            for (int i = 1; i <= 3; i++) sw_(spr + 16 * i, (uint32_t)(frame * 0x1000 + k * 16 + i));
            hle_call(c, 0x633180, 3, OBJ, spr, 4);
        }
        int before = ngfx;
        hle_call(c, 0x6332C0, 1, OBJ);
        if (frame == 0) printf("  frame: %d quadwords before the flush, %d in all\n", before, ngfx);
        CHECK_EQ(ngfx, 22);
        if (ngfx == 22) {
            for (int k = 0; k < 2; k++) for (int i = 1; i <= 3; i++) CHECK_EQ(gfx[k * 3 + i - 1], frame * 0x1000 + k * 16 + i);
            for (int i = 1; i <= 16; i++) CHECK_EQ(gfx[5 + i], 0xE0 + i);
        }
        if (nfail > fail0) break;
    }
    /* off (STR cleared under suspension): a later write into the ring sends nothing */
    hle_call(c, 0x633020, 2, OBJ, 1);
    ngfx = 0;
    WR(0x1000E000, RD(0x1000E000) | 8);
    hle_call(c, 0x632A80, 0);
    WR(0x10009000, 0x045);
    hle_call(c, 0x632AF0, 0);
    qtag(0x1000, 1, 3, 0);
    hle_call(c, 0x633180, 3, OBJ, 0x1000, 4);
    CHECK_EQ(ngfx, 0);
    WR(0x1000E000, 1);
    DONE();
}

/* ------------------------------------------------------------------ frame pacing */
static int guest_swaps;
void fn_00645ea0__guest(R5900Ctx *c) { CHECK_EQ(ARG(0), 0x1234); guest_swaps++; }
static void t_pacing(R5900Ctx *c)
{
    SECTION("a finished frame costs a field");
    HLE_FN(scar_swap_buffers);
    for (unsigned per = 0; per <= 2; per++) {
        scar_frame_min_fields = per;
        c->r[4].d[0] = 0x1234;
        HLE_CALL(scar_swap_buffers)(c);
        uint64_t f0 = hle_frame;
        for (int i = 0; i < 100; i++) HLE_CALL(scar_swap_buffers)(c);
        printf("  min fields %u: 100 frames took %llu vertical blanks\n", per, (unsigned long long)(hle_frame - f0));
        CHECK_EQ(hle_frame - f0, 100 * per);
    }
    scar_frame_min_fields = 1;
    /* a frame that already took longer does not wait again */
    HLE_CALL(scar_swap_buffers)(c);
    hle_wait_vsync();
    hle_wait_vsync();
    uint64_t f0 = hle_frame;
    HLE_CALL(scar_swap_buffers)(c);
    CHECK_EQ(hle_frame, f0);
    CHECK_EQ(guest_swaps, 305);
    DONE();
}

/* ------------------------------------------------------------------ run */
static const char *ov_dir;
static void g_main(R5900Ctx *c)
{
    c->r[28].d[0] = GP;
    c->r[29].d[0] = 0x4F0000;
#ifndef STOCK
    t_fibers(c);
    t_alarms(c);
    t_vu0(c);
    t_overlays(c, ov_dir);
    t_pacing(c);
#endif
    t_pad(c);
    t_dma(c);
    scar_engine_report();
    printf("%d checks passed, %d failed\n", nok, nfail);
    fflush(stdout);
    _exit(nfail ? 1 : 0);
}
const HleExtraFn hle_extra_fns[] = {
    {0, A_MAIN, g_main}, {0, A_LOOP, g_loop}, {0, A_NEST, g_nest}, {0, A_RET, g_ret}, {0, A_THREAD2, g_thread2},
    {0, A_T2FIB, g_t2fib}, {0, A_ALARM, g_alarm}, {0, A_NEVER, g_never}, {0, A_SUICIDE, g_suicide}, {0, A_VBL, g_vbl},
    {0, 0, 0}
};
const int hle_n_extra_fns = 10;
void hle_pack_boot_init(void) { scar_engine_init(); }

int main(int argc, char **argv)
{
    (void)argc;
    ov_dir = argv[1];
    setvbuf(stdout, NULL, _IONBF, 0);
    uint8_t *m = mmap(NULL, HLE_RAM_SIZE + 0x20000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    hle_ram = m + 0x10000;
    hle_boot_init(A_MAIN);
    hle_sched_run();
    printf("the scheduler returned\n");
    return 2;
}