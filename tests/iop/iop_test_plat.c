/* What the core's IOP / disc / SPU2 units need from the rest of the runtime, for iop_test.c on Windows: coroutines on
 * fibers, files, EE RAM, a log on stdout; the sound mixer is off. Test code only. */
#include <setjmp.h>
#include <stdlib.h>
#include "hle.h"
#include "hle_prof.h"
#include "hle_snd.h"

/* ---- fibers (kernel32, declared here: windows.h and hle.h share macro names) */
__declspec(dllimport) void *__stdcall ConvertThreadToFiber(void *);
__declspec(dllimport) void *__stdcall CreateFiber(size_t, void (__stdcall *)(void *), void *);
__declspec(dllimport) void __stdcall SwitchToFiber(void *);
static void __stdcall tramp(void *fn) { ((void (*)(void))fn)(); }
void *hle_plat_stack_alloc(size_t n) { (void)n; return (void *)1; }        /* the fiber brings its own stack */
void hle_plat_ctx_make(hle_hostctx *k, void *s, size_t n, void (*fn)(void)) { (void)s; k->fiber = CreateFiber(n, tramp, (void *)fn); }
void hle_plat_ctx_swap(hle_hostctx *from, hle_hostctx *to)
{
    if (!from->fiber) from->fiber = ConvertThreadToFiber(NULL);
    SwitchToFiber(to->fiber);
}

/* ---- log: also kept, so a test can look for a line */
char t_log[1 << 20];
size_t t_log_n;
int t_quiet;
void hle_plat_log_write(const char *s, size_t n)
{
    if (t_log_n + n < sizeof t_log) { memcpy(t_log + t_log_n, s, n); t_log_n += n; t_log[t_log_n] = 0; }
    if (!t_quiet) fwrite(s, 1, n, stdout);
}
void hle_logf(const char *fmt, ...)
{
    char b[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    hle_plat_log_write(b, strlen(b));
}

/* ---- files */
static FILE *fh[64];
int t_opens;
int hle_plat_open(const char *p)
{
    for (int i = 0; i < 64; i++) if (!fh[i]) { fh[i] = fopen(p, "rb"); t_opens += fh[i] != NULL; return fh[i] ? i : -1; }
    return -1;
}
int64_t hle_plat_pread(int h, uint64_t off, void *d, uint32_t n) { return _fseeki64(fh[h], (int64_t)off, SEEK_SET) ? -1 : (int64_t)fread(d, 1, n, fh[h]); }
int64_t hle_plat_size(int h) { _fseeki64(fh[h], 0, SEEK_END); return _ftelli64(fh[h]); }

/* ---- the rest of the run */
static uint8_t ram[HLE_RAM_SIZE];
uint8_t *hle_ram = ram;
uint32_t hle_ram_end = HLE_RAM_SIZE;
void (*hle_ram_written_hook)(uint32_t, uint32_t);
void (*hle_ram_writing_hook)(uint32_t, uint32_t);
uint64_t hle_vtime, hle_frame;
int hle_vblank_hz = 60, hle_verbose, hle_rtclock_on, hle_snd_on;
volatile int hle_pz_on;
volatile uint16_t hle_pz_game;
void hle_pz_scope_start(hle_pz_scope *s) { (void)s; }
void hle_pz_scope_stop(hle_pz_scope *s) { (void)s; }
void hle_time_charge(uint64_t c) { hle_vtime += c; }
double hle_host_seconds(void) { return 0; }
uint64_t hle_plat_pace_now_us(void) { return 0; }
void *hle_plat_big_alloc(size_t n) { return calloc(1, n); }
int hle_x_opt(const char *n, int d) { (void)n; return d; }
uint16_t hle_pad_read(uint8_t s[4]) { memset(s, 0x80, 4); return 0; }
void hle_sched_iop_due(uint64_t v) { (void)v; }
void hle_exit(int code) { printf("FAIL: hle_exit(%d)\n", code); fflush(stdout); exit(100 + code); }
void *gptr(uint32_t a, uint32_t n) { a &= HLE_RAM_SIZE - 1; if (n > HLE_RAM_SIZE - a) hle_exit(9); return ram + a; }
const char *gstr(uint32_t a) { return (const char *)gptr(a, 1); }
uint32_t t_intr_fn, t_intr_a0;
uint32_t hle_call_intr(uint32_t fn, uint32_t a0, uint32_t gp) { (void)gp; t_intr_fn = fn; t_intr_a0 = a0; return 0; }
static uint32_t cb;
HLE_SCE(sceCdCallback) { uint32_t old = cb; cb = ARG(0); RET(old); }

int hle_snd_init(uint8_t *r, uint32_t n) { (void)r; (void)n; return 0; }
void hle_snd_param(unsigned v, unsigned p, uint16_t x) { (void)v; (void)p; (void)x; }
void hle_snd_addr(unsigned v, unsigned w, uint32_t a) { (void)v; (void)w; (void)a; }
void hle_snd_key(unsigned c, uint32_t m, int on) { (void)c; (void)m; (void)on; }
void hle_snd_creg(unsigned c, unsigned i, uint32_t v) { (void)c; (void)i; (void)v; }
void hle_snd_ram_write(uint32_t a, uint32_t n) { (void)a; (void)n; }
void hle_snd_run(unsigned n) { (void)n; }
void hle_snd_voice_state(unsigned i, int *on, int *ph, int32_t *e, uint32_t *x) { (void)i; *on = *ph = 0; *e = 0; *x = 0; }
void hle_snd_report(void) {}

/* the platform's optional services: none (the core's weak references are not reliable as NULL in a PE link) */
void hle_plat_disc_lock(void) {}
void hle_plat_disc_unlock(void) {}
int hle_plat_worker_start(int k, void (*fn)(void)) { (void)k; (void)fn; return -1; }
int hle_plat_sema_new(void) { return -1; }
void hle_plat_sema_signal(int h) { (void)h; }
void hle_plat_sema_wait(int h) { (void)h; }
int hle_pack_iopc1_mode(void) { return 0; }
