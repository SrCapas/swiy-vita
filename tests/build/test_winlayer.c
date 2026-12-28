/* test_winlayer.c - checks of the Windows layer (src/win). Run by Test-WinLayer.ps1: no argument = the checks that
 * return; an argument = one case that ends the process through a signal handler (exit code 6 expected). */
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <fenv.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#include <xmmintrin.h>

static int bad, count;
#define CHECK(x) do { count++; if (!(x)) { bad++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

int weak_absent(int) __attribute__((weak));
extern const int weak_absent_data __attribute__((weak));
int weak_present(int) __attribute__((weak));
int weak_overridden(void);
__attribute__((weak, noinline)) int weak_defined(int x) { return x + 1; }

#define STK (64u << 20)
static ucontext_t mainc, co[3];
static int trace[16], ntr;
static void *mkstack(size_t n)
{
    void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) return NULL;
    mprotect(p, 65536, PROT_NONE);
    return p;
}
static size_t used(void *s, size_t n)
{
    size_t np = n / 4096, i;
    unsigned char *v = malloc(np);
    if (mincore(s, n, v)) { free(v); return 0; }
    for (i = 16; i < np && !(v[i] & 1); i++) {}
    free(v);
    return n - i * 4096;
}
__attribute__((noinline)) static int deep(int n) { volatile char b[1500]; memset((void *)b, n, sizeof b); return n ? deep(n - 1) + b[7] : 0; }
__attribute__((noinline)) static int big(int n) { volatile char b[300000]; b[0] = 1; b[299999] = (char)n; return b[0] + b[299999]; }
static double sink;
static void co_a(void)
{
    double x = 1.5, y = 2.25;
    for (int i = 0; i < 3; i++) { trace[ntr++] = 10 + i; x = x * y; swapcontext(&co[0], &co[1]); }
    sink = x;
    char t[200];
    snprintf(t, sizeof t, "%.3f %s", x, "printf on a coroutine stack");
    CHECK(!strcmp(t, "17.086 printf on a coroutine stack"));
    deep(2000);                                             /* 3 MB by guard-page growth */
    CHECK(big(3) == 4);
    swapcontext(&co[0], &mainc);
}
static void co_b(void)
{
    volatile double z = 7;
    for (int i = 0;; i++) { trace[ntr++] = 20 + i; z += i; swapcontext(&co[1], &co[0]); }
}
static void co_round(void) { CHECK((_mm_getcsr() & 0x8040) == 0x8040); fesetround(FE_TONEAREST); swapcontext(&co[2], &mainc); }
static int linked;
static void co_link(void) { linked = 1; }

static sem_t sem;
static void *thr(void *a) { sem_wait(&sem); *(int *)a = 5; return NULL; }

static volatile int alarms;
static volatile uint64_t spin;
static int alarm_frames, alarm_has_spin;
static void on_alarm(int s)
{
    (void)s;
    void *f[32];
    int n = backtrace(f, 32);
    char **y = backtrace_symbols(f, n);
    alarm_frames = n;
    for (int i = 0; i < n; i++) if (strstr(y[i], "(spin_here+")) alarm_has_spin = 1;
    free(y);
    alarms++;
}
__attribute__((noinline)) static void spin_here(void) { while (alarms < 3) spin++; }

static void on_fault(int sig, siginfo_t *si, void *uc)
{
    (void)uc;
    printf("signal %d (%s) address %p\n", sig, strsignal(sig), si->si_addr);
    void *f[64];
    int n = backtrace(f, 64);
    char **y = backtrace_symbols(f, n);
    for (int i = 0; i < n && i < 6; i++) printf("  %s\n", strchr(y[i], '('));
    fflush(stdout);
    _exit(6);
}
static void faults(void)
{
    struct sigaction a;
    memset(&a, 0, sizeof a);
    a.sa_sigaction = on_fault;
    a.sa_flags = SA_SIGINFO | SA_ONSTACK;
    int s[] = {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT};
    for (int i = 0; i < 5; i++) CHECK(sigaction(s[i], &a, NULL) == 0);
}
__attribute__((noinline)) static void null_write(void) { *(volatile int *)(uintptr_t)0x1234 = 1; }
__attribute__((noinline)) static int forever(int n) { volatile char b[600]; b[n % 600] = 1; return forever(n + 1) + b[n % 599]; }
__attribute__((noinline)) static void bad_memcpy(void) { char b[64]; volatile size_t n = 64; memcpy(b, (void *)(uintptr_t)0x5000, n); printf("%d", b[3]); }
static const char *which;
static void crash(void)
{
    if (!strcmp(which, "segv")) null_write();
    if (!strcmp(which, "overflow")) forever(0);
    if (!strcmp(which, "memcpy")) bad_memcpy();
    if (!strcmp(which, "call0")) { void (*volatile f)(void) = 0; f(); }
    if (!strcmp(which, "div")) { volatile int z = 0; printf("%d", 5 / z); }
    if (!strcmp(which, "ill")) __asm__ volatile("ud2");
    if (!strcmp(which, "abort")) abort();
    if (!strcmp(which, "guard")) *(volatile char *)co[0].uc_stack.ss_sp = 1;
    printf("no crash\n");
}
static void run_co(int i, void (*fn)(void), void *st)
{
    getcontext(&co[i]);
    co[i].uc_stack.ss_sp = st;
    co[i].uc_stack.ss_size = STK;
    co[i].uc_link = NULL;
    makecontext(&co[i], fn, 0);
}

int main(int argc, char **argv)
{
    void *s0 = mkstack(STK), *s1 = mkstack(STK);
    if (argc > 1) {
        which = argv[1];
        faults();
        co[0].uc_stack.ss_sp = s0;
        if (argc > 2) { crash(); return 9; }                /* on the main stack */
        run_co(0, crash, s0);
        swapcontext(&mainc, &co[0]);
        return 9;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    CHECK(sizeof(off_t) == 8 && sizeof(((struct stat *)0)->st_size) == 8 && sizeof(time_t) == 8);
    CHECK(!weak_absent && !&weak_absent_data && weak_present && weak_present(4) == 8 && weak_overridden() == 2);

    /* contexts */
    CHECK(s0 && s1);
    run_co(0, co_a, s0);
    run_co(1, co_b, s1);
    swapcontext(&mainc, &co[0]);
    int want[] = {10, 20, 11, 21, 12, 22};
    CHECK(ntr == 6 && !memcmp(trace, want, sizeof want));
    CHECK(sink == 1.5 * 2.25 * 2.25 * 2.25);
    size_t u0 = used(s0, STK), u1 = used(s1, STK);
    printf("stack used: %u KB, %u KB\n", (unsigned)(u0 >> 10), (unsigned)(u1 >> 10));
    CHECK(u0 > 2000u * 1500 && u0 < (4u << 20));
    CHECK(u1 > 0 && u1 < 65536);
    unsigned csr = _mm_getcsr();
    fesetround(FE_TOWARDZERO);
    _mm_setcsr(_mm_getcsr() | 0x8040);
    run_co(2, co_round, s1);                                 /* a stack used again */
    swapcontext(&mainc, &co[2]);
    CHECK(fegetround() == FE_TOWARDZERO && (_mm_getcsr() & 0x8040) == 0x8040);
    fesetround(FE_TONEAREST);
    _mm_setcsr(csr);
    run_co(2, co_link, s1);
    co[2].uc_link = &mainc;
    swapcontext(&mainc, &co[2]);
    CHECK(linked == 1);
    volatile int passes = 0;
    ucontext_t g;
    getcontext(&g);
    if (++passes < 3) setcontext(&g);
    CHECK(passes == 3);

    /* mappings */
    char *z = mmap(NULL, 1 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    faults();                                               /* (installs the handler that commits on touch) */
    z[777777] = 3;
    CHECK(z[777777] == 3 && z[777776] == 0 && munmap(z, 1 << 20) == 0);
    CHECK(mmap(NULL, 4096, PROT_READ, MAP_SHARED, 3, 0) == MAP_FAILED && errno == ENOTSUP);

    /* files: binary data, 64-bit offsets (a sparse 5 GB file), position kept */
    const char *fn = "winlayer_test.bin";
    int fd = open(fn, O_RDWR | O_CREAT | O_TRUNC, 0644);
    char b[8] = {'a', '\r', '\n', 26, 'b', '\n', 0, 'c'}, r[8] = {0};
    CHECK(fd >= 0 && write(fd, b, 8) == 8 && pread(fd, r, 8, 0) == 8 && !memcmp(b, r, 8));
    CHECK(lseek(fd, 0, SEEK_CUR) == 8 && pread(fd, r, 8, 4) == 4 && pread(fd, r, 8, 100) == 0);
    struct stat st;
    CHECK(fstat(fd, &st) == 0 && st.st_size == 8);
    close(fd);
    CHECK(system("fsutil sparse setflag winlayer_test.bin >nul") == 0);
    fd = open(fn, O_RDWR);
    CHECK(pwrite(fd, b, 8, 5000000000ll) == 8);
    memset(r, 0, 8);
    CHECK(pread(fd, r, 8, 5000000000ll) == 8 && !memcmp(b, r, 8) && fstat(fd, &st) == 0 && st.st_size == 5000000008ll);
    close(fd);
    CHECK(pread(-1, r, 1, 0) == -1 && errno == EBADF);
    struct tm tm = {.tm_year = 105, .tm_mon = 9, .tm_mday = 26, .tm_hour = 12}, back;
    time_t t = timegm(&tm);
    CHECK(t == 1130328000 && gmtime_r(&t, &back) && back.tm_hour == 12 && back.tm_mday == 26);
    struct timeval tv[2] = {{t, 0}, {t, 0}};
    CHECK(utimes(fn, tv) == 0 && stat(fn, &st) == 0 && st.st_mtime == t);
    unlink(fn);
    rmdir("winlayer_dir");
    CHECK(mkdir("winlayer_dir", 0755) == 0 && mkdir("winlayer_dir", 0755) == -1 && errno == EEXIST);
    CHECK(stat("winlayer_dir/", &st) == 0 && S_ISDIR(st.st_mode));
    DIR *d = opendir("winlayer_dir/");
    CHECK(d && readdir(d));
    if (d) closedir(d);
    CHECK(rmdir("winlayer_dir") == 0);

    /* time, threads */
    struct timespec a, e, w = {0, 2000000};
    clock_gettime(CLOCK_MONOTONIC, &a);
    for (int i = 0; i < 20; i++) nanosleep(&w, NULL);
    clock_gettime(CLOCK_MONOTONIC, &e);
    double ms = (e.tv_sec - a.tv_sec) * 1e3 + (e.tv_nsec - a.tv_nsec) / 1e6;
    printf("20 x nanosleep(2 ms) = %.1f ms\n", ms);
    CHECK(ms >= 40 && ms < 120);
    int got = 0;
    pthread_t th;
    CHECK(sem_init(&sem, 0, 0) == 0 && pthread_create(&th, NULL, thr, &got) == 0);
    sem_post(&sem);
    pthread_join(th, NULL);
    CHECK(got == 5);
    void *pm = NULL;
    CHECK(posix_memalign(&pm, 4096, 1 << 20) == 0 && !((uintptr_t)pm & 4095));

    /* names, alarm */
    Dl_info di;
    CHECK(dladdr((char *)(uintptr_t)null_write + 3, &di) && di.dli_sname && !strcmp(di.dli_sname, "null_write"));
    CHECK(dladdr((void *)(uintptr_t)weak_defined, &di) && di.dli_sname && !strcmp(di.dli_sname, "weak_defined"));
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_alarm;
    sigaction(SIGALRM, &sa, NULL);
    struct itimerval it = {{0, 50000}, {0, 50000}};
    CHECK(setitimer(ITIMER_REAL, &it, NULL) == 0);
    spin_here();
    CHECK(alarm_has_spin && alarm_frames >= 2);
    int before = alarms;
    struct timespec s1s = {1, 200000000};
    nanosleep(&s1s, NULL);                                  /* blocked in the system: still delivered */
    CHECK(alarms > before);
    printf("%d checks, %d failed\n", count, bad);
    fflush(stdout);
    _exit(bad ? 1 : 0);
}
