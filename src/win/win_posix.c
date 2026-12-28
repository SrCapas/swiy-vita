/* win_posix.c - Windows x64 layer: files, time, memory mappings and contexts for the core's host harness
 * (hle/host/hle_host.c), which is written for Linux. */
#define WIN_LAYER_IMPL 1
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#include "win_layer.h"

int _dowildcard = 0;                            /* arguments such as "*00123456" are not file patterns */

void win_complain(const char *fmt, ...)
{
    char b[600];
    int k = snprintf(b, sizeof b, "WINLAYER: ");
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b + k, sizeof b - k - 1, fmt, ap);
    va_end(ap);
    strcat(b, "\n");
    DWORD w;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), b, (DWORD)strlen(b), &w, NULL);   /* no C library lock */
}

void win_die(const char *fmt, ...)
{
    char b[500];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    win_complain("FATAL: %s", b);
    TerminateProcess(GetCurrentProcess(), 70);
    for (;;) Sleep(1000);
}

__attribute__((constructor)) static void win_init(void)
{
    _fmode = _O_BINARY;                         /* open() and fopen() without "t": no CR LF / Ctrl-Z translation */
    _setmode(1, _O_BINARY);
    _setmode(2, _O_BINARY);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
}

static int fail(int e) { errno = e; return -1; }
static int win_errno(DWORD e)
{
    switch (e) {
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: return ENOENT;
    case ERROR_ACCESS_DENIED: case ERROR_SHARING_VIOLATION: return EACCES;
    case ERROR_INVALID_HANDLE: return EBADF;
    case ERROR_NOT_ENOUGH_MEMORY: case ERROR_COMMITMENT_LIMIT: return ENOMEM;
    case ERROR_DISK_FULL: return ENOSPC;
    default: return EIO;
    }
}

/* ------------------------------------------------------------------ files */
static ssize_t pio(int fd, void *b, size_t n, long long off, int wr)
{
    HANDLE h = fd < 0 ? INVALID_HANDLE_VALUE : (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) return fail(EBADF);
    if (off < 0) return fail(EINVAL);
    LARGE_INTEGER zero = {.QuadPart = 0}, was;
    int seekable = SetFilePointerEx(h, zero, &was, FILE_CURRENT);
    size_t done = 0;
    int err = 0;
    while (done < n) {
        DWORD want = n - done > 0x40000000u ? 0x40000000u : (DWORD)(n - done), got = 0;
        OVERLAPPED o = {0};
        o.Offset = (DWORD)(off + done);
        o.OffsetHigh = (DWORD)((unsigned long long)(off + done) >> 32);
        BOOL ok = wr ? WriteFile(h, (char *)b + done, want, &got, &o) : ReadFile(h, (char *)b + done, want, &got, &o);
        if (!ok) {
            DWORD e = GetLastError();
            if (e != ERROR_HANDLE_EOF) err = win_errno(e);
            break;
        }
        done += got;
        if (got < want) break;
    }
    if (seekable) SetFilePointerEx(h, was, NULL, FILE_BEGIN);   /* POSIX: the file position does not move */
    if (err && !done) return fail(err);
    return (ssize_t)done;
}
ssize_t pread(int fd, void *dst, size_t n, long long off) { return pio(fd, dst, n, off, 0); }
ssize_t pwrite(int fd, const void *src, size_t n, long long off) { return pio(fd, (void *)src, n, off, 1); }

int win_mkdir(const char *path) { return _mkdir(path); }

int win_stat(const char *path, struct stat *st)
{
    char b[1200];
    size_t n = strlen(path);
    if (n >= sizeof b) return fail(ENAMETOOLONG);
    memcpy(b, path, n + 1);
    int slash = 0;
    while (n > 1 && (b[n - 1] == '/' || b[n - 1] == '\\') && b[n - 2] != ':') { b[--n] = 0; slash = 1; }
    if (stat(b, st) != 0) return -1;
    if (slash && !S_ISDIR(st->st_mode)) return fail(ENOTDIR);
    return 0;
}

int utimes(const char *path, const struct timeval tv[2])
{
    HANDLE h = CreateFileA(path, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) return fail(win_errno(GetLastError()));
    FILETIME ft[2];
    for (int i = 0; i < 2; i++) {
        ULARGE_INTEGER u;
        u.QuadPart = ((unsigned long long)tv[i].tv_sec + 11644473600ull) * 10000000ull + (unsigned long long)tv[i].tv_usec * 10;
        ft[i].dwLowDateTime = u.LowPart;
        ft[i].dwHighDateTime = u.HighPart;
    }
    BOOL ok = SetFileTime(h, NULL, &ft[0], &ft[1]);
    DWORD e = GetLastError();
    CloseHandle(h);
    return ok ? 0 : fail(win_errno(e));
}

long sysconf(int name)
{
    if (name == _SC_PAGESIZE) return 4096;
    win_complain("sysconf(%d) is not implemented", name);
    return fail(EINVAL);
}

/* ------------------------------------------------------------------ environment */
int setenv(const char *name, const char *value, int overwrite)
{
    if (!name || !*name || strchr(name, '=')) return fail(EINVAL);
    if (!overwrite && getenv(name)) return 0;
    if (!*value) {                                           /* Windows has no empty variables: it would be removed */
        win_complain("setenv(%s, \"\"): an empty value cannot be stored on Windows", name);
        return fail(ENOTSUP);
    }
    return _putenv_s(name, value) ? -1 : 0;
}
int unsetenv(const char *name)
{
    if (!name || !*name || strchr(name, '=')) return fail(EINVAL);
    return _putenv_s(name, "") ? -1 : 0;
}

/* ------------------------------------------------------------------ time */
time_t win_timegm(struct tm *tm) { return _mkgmtime(tm); }
struct tm *win_gmtime_r(const time_t *t, struct tm *tm) { return _gmtime64_s(tm, t) ? NULL : tm; }
struct tm *win_localtime_r(const time_t *t, struct tm *tm) { return _localtime64_s(tm, t) ? NULL : tm; }

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 2
#endif
int win_nanosleep(const struct timespec *ts, struct timespec *left)
{
    if (left) { left->tv_sec = 0; left->tv_nsec = 0; }
    if (ts->tv_sec < 0 || ts->tv_nsec < 0 || ts->tv_nsec > 999999999) return fail(EINVAL);
    LARGE_INTEGER due = {.QuadPart = -((long long)ts->tv_sec * 10000000 + (ts->tv_nsec + 99) / 100)};
    if (!due.QuadPart) return 0;
    HANDLE t = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (t && SetWaitableTimer(t, &due, 0, NULL, NULL, FALSE)) WaitForSingleObject(t, INFINITE);
    else Sleep((DWORD)(-due.QuadPart / 10000) + 1);          /* Windows before 10 1803 */
    if (t) CloseHandle(t);
    return 0;
}

/* ------------------------------------------------------------------ memory */
int posix_memalign(void **out, size_t align, size_t n)
{
    if (align < sizeof(void *) || (align & (align - 1))) return EINVAL;
    void *p = _aligned_malloc(n, align);                     /* (free() would corrupt the heap: _aligned_free only) */
    if (!p) return ENOMEM;
    *out = p;
    return 0;
}

#define MAX_MAPS 1024
static struct { char *p; size_t n; int lazy, prot; char *none_hi; } maps[MAX_MAPS];   /* [p, none_hi) = PROT_NONE */
static int n_maps;
static SRWLOCK maps_lock = SRWLOCK_INIT;

static int map_of(const void *a)
{
    for (int i = 0; i < n_maps; i++)
        if (maps[i].p && (char *)a >= maps[i].p && (char *)a < maps[i].p + maps[i].n) return i;
    return -1;
}

static DWORD page_prot(int prot)
{
    if (prot == PROT_NONE) return PAGE_NOACCESS;
    if (prot == PROT_READ) return PAGE_READONLY;
    if (prot == (PROT_READ | PROT_WRITE) || prot == PROT_WRITE) return PAGE_READWRITE;
    return 0;
}

void *mmap(void *addr, size_t n, int prot, int flags, int fd, long long off)
{
    DWORD pp = page_prot(prot);
    if (addr || !n || !pp || fd != -1 || off || !(flags & MAP_ANONYMOUS) || !(flags & MAP_PRIVATE) || (flags & MAP_FIXED)) {
        win_complain("mmap(%p, %llu, prot %d, flags %x, fd %d): only anonymous private mappings are implemented", addr,
                     (unsigned long long)n, prot, flags, fd);
        errno = ENOTSUP;
        return MAP_FAILED;
    }
    n = (n + 4095) & ~(size_t)4095;
    int lazy = !!(flags & MAP_NORESERVE);
    void *p = VirtualAlloc(NULL, n, lazy ? MEM_RESERVE : MEM_RESERVE | MEM_COMMIT, pp);
    if (!p) { errno = win_errno(GetLastError()); return MAP_FAILED; }
    AcquireSRWLockExclusive(&maps_lock);
    int i = 0;
    while (i < n_maps && maps[i].p) i++;
    if (i < MAX_MAPS) {
        maps[i].n = n;
        maps[i].lazy = lazy;
        maps[i].prot = prot;
        maps[i].none_hi = p;
        maps[i].p = p;
        if (i == n_maps) n_maps++;
    }
    ReleaseSRWLockExclusive(&maps_lock);
    if (i == MAX_MAPS) {
        VirtualFree(p, 0, MEM_RELEASE);
        win_complain("mmap: more than %d mappings", MAX_MAPS);
        errno = ENOMEM;
        return MAP_FAILED;
    }
    return p;
}

int munmap(void *p, size_t n)
{
    n = (n + 4095) & ~(size_t)4095;
    AcquireSRWLockExclusive(&maps_lock);
    int i = map_of(p), ok = i >= 0 && maps[i].p == p && maps[i].n == n;
    if (ok) maps[i].p = NULL;
    ReleaseSRWLockExclusive(&maps_lock);
    if (!ok) { win_complain("munmap(%p, %llu): not a whole mapping", p, (unsigned long long)n); return fail(EINVAL); }
    return VirtualFree(p, 0, MEM_RELEASE) ? 0 : fail(EINVAL);
}

int mprotect(void *p, size_t n, int prot)
{
    DWORD pp = page_prot(prot), old;
    int i = map_of(p);
    char *a = p, *end = a + ((n + 4095) & ~(size_t)4095);
    if (!pp || ((uintptr_t)p & 4095) || i < 0 || end > maps[i].p + maps[i].n) {
        win_complain("mprotect(%p, %llu, %d): not inside a mapping of this layer, or an unsupported protection", p,
                     (unsigned long long)n, prot);
        return fail(EINVAL);
    }
    if (maps[i].lazy) {                                      /* the start of the mapping only: a stack's guard zone */
        if (a != maps[i].p || (prot != PROT_NONE && prot != maps[i].prot)) {
            win_complain("mprotect on a MAP_NORESERVE mapping: only PROT_NONE / the original protection, from its start");
            return fail(ENOTSUP);
        }
        maps[i].none_hi = prot == PROT_NONE ? end : a;
    }
    while (a < end) {
        MEMORY_BASIC_INFORMATION m;
        if (!VirtualQuery(a, &m, sizeof m)) return fail(EINVAL);
        char *e = (char *)m.BaseAddress + m.RegionSize;
        if (e > end) e = end;
        if (m.State == MEM_COMMIT && !VirtualProtect(a, e - a, pp, &old)) return fail(EACCES);
        a = e;
    }
    return 0;
}

int mincore(void *p, size_t n, unsigned char *vec)
{
    char *a = p, *end = a + ((n + 4095) & ~(size_t)4095);
    if ((uintptr_t)p & 4095) return fail(EINVAL);
    while (a < end) {
        MEMORY_BASIC_INFORMATION m;
        if (!VirtualQuery(a, &m, sizeof m) || m.State == MEM_FREE) return fail(ENOMEM);
        char *e = (char *)m.BaseAddress + m.RegionSize;
        if (e > end) e = end;
        memset(vec + ((a - (char *)p) >> 12), m.State == MEM_COMMIT && !(m.Protect & (PAGE_GUARD | PAGE_NOACCESS)), (e - a) >> 12);
        a = e;
    }
    return 0;
}

int win_lazy_commit(void *a)
{
    int i = map_of(a);
    if (i < 0 || !maps[i].lazy || (char *)a < maps[i].none_hi) return 0;
    MEMORY_BASIC_INFORMATION m;
    if (!VirtualQuery(a, &m, sizeof m) || m.State != MEM_RESERVE) return 0;
    return VirtualAlloc((void *)((uintptr_t)a & ~(uintptr_t)4095), 4096, MEM_COMMIT, page_prot(maps[i].prot)) != NULL;
}

/* ------------------------------------------------------------------ contexts (the switch: win_ctx.S) */
void win_ctx_entry(void);

static int plain_page(char *page)                            /* committed, and not a guard page */
{
    MEMORY_BASIC_INFORMATION m;
    return VirtualQuery(page, &m, sizeof m) && m.State == MEM_COMMIT && !(m.Protect & (PAGE_GUARD | PAGE_NOACCESS));
}

void win_stack_prepare(void *sp, size_t size, uint64_t *base, uint64_t *limit, uint64_t *dealloc)
{
    char *lo = sp, *top = (char *)(((uintptr_t)sp + size) & ~(uintptr_t)15);
    *base = (uint64_t)(uintptr_t)top;
    int i = map_of(sp);
    if (i < 0 || !maps[i].lazy) {                            /* ordinary memory: all of it is there already */
        *limit = *dealloc = (uint64_t)(uintptr_t)lo;
        return;
    }
    if (lo < maps[i].none_hi) lo = maps[i].none_hi;
    *dealloc = (uint64_t)(uintptr_t)lo;
    char *page = (char *)((uintptr_t)(top - 1) & ~(uintptr_t)4095);
    if (plain_page(page)) {                                  /* used before: keep what it grew to */
        while (page - 4096 >= lo && plain_page(page - 4096)) page -= 4096;
        *limit = (uint64_t)(uintptr_t)page;
        return;
    }
    /* two pages and a guard page: Windows moves the guard down as the stack grows (the thread-block bounds say where) */
    char *first = page - 4096;
    if (first - 4096 < lo) win_die("makecontext: a stack of %llu bytes is too small", (unsigned long long)size);
    if (!VirtualAlloc(first - 4096, 3 * 4096, MEM_COMMIT, PAGE_READWRITE))
        win_die("makecontext: cannot commit stack memory (%lu)", GetLastError());
    DWORD old;
    if (!VirtualProtect(first - 4096, 4096, PAGE_READWRITE | PAGE_GUARD, &old))
        win_die("makecontext: cannot set the guard page (%lu)", GetLastError());
    *limit = (uint64_t)(uintptr_t)first;
}

void makecontext(ucontext_t *u, void (*fn)(void), int argc, ...)
{
    if (argc) win_die("makecontext with %d arguments is not implemented", argc);
    if (!u->uc_stack.ss_sp || !u->uc_stack.ss_size) win_die("makecontext without uc_stack");
    mcontext_t *m = &u->uc_mcontext;                         /* MXCSR / x87 control: as getcontext found them */
    win_stack_prepare(u->uc_stack.ss_sp, u->uc_stack.ss_size, &m->stack_base, &m->stack_limit, &m->stack_dealloc);
    uint64_t *sp = (uint64_t *)(uintptr_t)(m->stack_base - 64);
    sp[-1] = 0;                                              /* return address 0: the end of a backtrace */
    m->rsp = (uint64_t)(uintptr_t)(sp - 1);
    m->rip = (uint64_t)(uintptr_t)win_ctx_entry;
    m->rbx = (uint64_t)(uintptr_t)fn;
    m->rsi = (uint64_t)(uintptr_t)u;
    m->rbp = 0;
}

void win_ctx_done(ucontext_t *u)
{
    if (u->uc_link) setcontext(u->uc_link);
    win_die("a context function returned and has no uc_link");
}
void win_ctx_bad(void) { win_die("setcontext / swapcontext to a context that was never filled in"); }
