/* win_signal.c - Windows x64 layer: signals for the core's host harness.
 *  - SIGSEGV SIGBUS SIGFPE SIGILL: a vectored exception handler; the sigaction handler runs on a separate 1 MB stack
 *    (a stack overflow can be reported too). When it returns, the faulting instruction runs again, as on Linux.
 *  - SIGABRT SIGTERM SIGINT: the C library's signal().
 *  - SIGALRM (setitimer ITIMER_REAL): a timer thread calls the handler while the main thread is suspended at a point where
 *    it holds no C library lock; a main thread that stays inside system calls for 0.5 s is not suspended meanwhile.
 *  backtrace() inside a handler gives the chain of the interrupted code. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <errno.h>
#include <execinfo.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <ucontext.h>
#include "win_layer.h"

void win_ctx_entry(void);
#define MAX_FRAMES 128
typedef struct { void *f[MAX_FRAMES]; int n; } Chain;
static DWORD tls_chain = TLS_OUT_OF_INDEXES;                 /* Chain of the code a handler interrupted */
static HANDLE main_thread;
static HMODULE sysmod[3];
static struct sigaction acts[32];

char *strsignal(int s)
{
    switch (s) {
    case SIGSEGV: return "Segmentation fault";
    case SIGBUS: return "Bus error";
    case SIGFPE: return "Arithmetic exception";
    case SIGILL: return "Illegal instruction";
    case SIGABRT: return "Aborted";
    case SIGTERM: return "Terminated";
    case SIGINT: return "Interrupt";
    case SIGALRM: return "Alarm clock";
    }
    return "Unknown signal";
}

/* ------------------------------------------------------------------ call chains */
static int readable(uint64_t a)
{
    MEMORY_BASIC_INFORMATION m;
    return VirtualQuery((void *)(uintptr_t)a, &m, sizeof m) && m.State == MEM_COMMIT && !(m.Protect & (PAGE_NOACCESS | PAGE_GUARD));
}

static int unwind(CONTEXT *c, void **out, int max)
{
    int n = 0;
    while (n < max && (c->Rip || !n)) {
        out[n++] = (void *)(uintptr_t)c->Rip;
        if (c->Rip >= (uintptr_t)win_ctx_entry && c->Rip < (uintptr_t)win_ctx_entry + 32) break;    /* a coroutine's first frame */
        if ((c->Rsp & 7) || !readable(c->Rsp)) break;
        DWORD64 base;
        /* a return address may lie just after its function (a call that does not return): look up the call itself */
        PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(n > 1 ? c->Rip - 1 : c->Rip, &base, NULL);
        if (f) {
            void *hd;
            DWORD64 ef;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c->Rip, f, c, &hd, &ef, NULL);
        } else {
            c->Rip = *(DWORD64 *)(uintptr_t)c->Rsp;
            c->Rsp += 8;
        }
    }
    return n;
}

__attribute__((noinline)) int backtrace(void **fr, int max)
{
    Chain *ch = tls_chain != TLS_OUT_OF_INDEXES ? TlsGetValue(tls_chain) : NULL;
    if (ch) {
        int n = ch->n < max ? ch->n : max;
        memcpy(fr, ch->f, n * sizeof *fr);
        return n;
    }
    CONTEXT c;
    RtlCaptureContext(&c);
    void *t[MAX_FRAMES];
    int n = unwind(&c, t, MAX_FRAMES) - 1;                   /* (not this function) */
    if (n > max) n = max;
    if (n > 0) memcpy(fr, t + 1, n * sizeof *fr);
    return n > 0 ? n : 0;
}

/* ------------------------------------------------------------------ faults */
static char sig_stack[1 << 20] __attribute__((aligned(16)));
static ucontext_t sig_ctx, sig_back;
static volatile LONG sig_owner;                              /* the thread id whose handler runs */
static struct { int sig; siginfo_t si; ucontext_t uc; Chain ch; } cur;

static void run_handler(void)
{
    struct sigaction *a = &acts[cur.sig];
    TlsSetValue(tls_chain, &cur.ch);
    if (a->sa_flags & SA_SIGINFO) a->sa_sigaction(cur.sig, &cur.si, &cur.uc);
    else a->sa_handler(cur.sig);
    TlsSetValue(tls_chain, NULL);
    setcontext(&sig_back);
}

/* 1: the handler ran and returned; 0: no handler for it */
static int deliver(int sig, void *addr, const CONTEXT *c, unsigned long code)
{
    if (!acts[sig].sa_handler) return 0;
    LONG me = (LONG)GetCurrentThreadId();
    if (sig_owner == me)
        win_die("exception %08lx at %p (address %p) inside the handler of signal %d", code, (void *)(uintptr_t)c->Rip, addr, cur.sig);
    while (InterlockedCompareExchange(&sig_owner, me, 0)) Sleep(1);
    static CONTEXT w;                                        /* (static: after a stack overflow little stack is left) */
    w = *c;
    cur.sig = sig;
    cur.si = (siginfo_t){.si_signo = sig, .si_code = (int)code, .si_addr = addr};
    cur.ch.n = unwind(&w, cur.ch.f, MAX_FRAMES);
    memset(&cur.uc, 0, sizeof cur.uc);
    mcontext_t *m = &cur.uc.uc_mcontext;
    m->rbx = c->Rbx; m->rbp = c->Rbp; m->rsi = c->Rsi; m->rdi = c->Rdi;
    m->r12 = c->R12; m->r13 = c->R13; m->r14 = c->R14; m->r15 = c->R15;
    m->rsp = c->Rsp; m->rip = c->Rip; m->mxcsr = c->MxCsr;
    getcontext(&sig_ctx);
    sig_ctx.uc_stack.ss_sp = sig_stack;
    sig_ctx.uc_stack.ss_size = sizeof sig_stack;
    sig_ctx.uc_link = NULL;
    makecontext(&sig_ctx, run_handler, 0);
    swapcontext(&sig_back, &sig_ctx);
    InterlockedExchange(&sig_owner, 0);
    return 1;
}

static int sig_of(DWORD code)
{
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: case EXCEPTION_STACK_OVERFLOW: case STATUS_GUARD_PAGE_VIOLATION: return SIGSEGV;
    case EXCEPTION_IN_PAGE_ERROR: case EXCEPTION_DATATYPE_MISALIGNMENT: return SIGBUS;
    case EXCEPTION_ILLEGAL_INSTRUCTION: case EXCEPTION_PRIV_INSTRUCTION: return SIGILL;
    case EXCEPTION_INT_DIVIDE_BY_ZERO: case EXCEPTION_INT_OVERFLOW: case EXCEPTION_FLT_DIVIDE_BY_ZERO:
    case EXCEPTION_FLT_INVALID_OPERATION: case EXCEPTION_FLT_OVERFLOW: case EXCEPTION_FLT_UNDERFLOW:
    case EXCEPTION_FLT_INEXACT_RESULT: case EXCEPTION_FLT_DENORMAL_OPERAND: return SIGFPE;
    }
    return 0;
}

static void *fault_addr(const EXCEPTION_RECORD *r)
{
    return (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION || r->ExceptionCode == EXCEPTION_IN_PAGE_ERROR ||
            r->ExceptionCode == STATUS_GUARD_PAGE_VIOLATION) && r->NumberParameters >= 2
           ? (void *)(uintptr_t)r->ExceptionInformation[1] : r->ExceptionAddress;
}

static LONG CALLBACK on_exception(EXCEPTION_POINTERS *e)
{
    EXCEPTION_RECORD *r = e->ExceptionRecord;
    int sig = sig_of(r->ExceptionCode);
    if (!sig) return EXCEPTION_CONTINUE_SEARCH;
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && win_lazy_commit(fault_addr(r))) return EXCEPTION_CONTINUE_EXECUTION;
    /* Windows' own code may fault on purpose and handle it itself; when it does not, on_unhandled gets the exception */
    MEMORY_BASIC_INFORMATION m;
    if (VirtualQuery((void *)(uintptr_t)e->ContextRecord->Rip, &m, sizeof m))
        for (int i = 0; i < 3; i++) if (sysmod[i] && m.AllocationBase == (void *)sysmod[i]) return EXCEPTION_CONTINUE_SEARCH;
    return deliver(sig, fault_addr(r), e->ContextRecord, r->ExceptionCode) ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
}

static LONG WINAPI on_unhandled(EXCEPTION_POINTERS *e)
{
    EXCEPTION_RECORD *r = e->ExceptionRecord;
    int sig = sig_of(r->ExceptionCode);
    if (sig && deliver(sig, fault_addr(r), e->ContextRecord, r->ExceptionCode)) return EXCEPTION_CONTINUE_EXECUTION;
    win_complain("unhandled Windows exception %08lx at %p", (unsigned long)r->ExceptionCode, r->ExceptionAddress);
    return EXCEPTION_CONTINUE_SEARCH;
}

/* the frame handler of a coroutine's first frame (win_ctx.S): Windows' top-level filter is not below it */
EXCEPTION_DISPOSITION win_ctx_last_chance(EXCEPTION_RECORD *r, void *frame, CONTEXT *c, void *disp)
{
    (void)frame;
    (void)disp;
    EXCEPTION_POINTERS e = {r, c};
    return on_unhandled(&e) == EXCEPTION_CONTINUE_EXECUTION ? ExceptionContinueExecution : ExceptionContinueSearch;
}

static void install(void)
{
    static LONG done;
    if (InterlockedExchange(&done, 1)) return;
    win_symbols_load();                                      /* now, not inside a handler */
    sysmod[0] = GetModuleHandleA("ntdll.dll");
    sysmod[1] = GetModuleHandleA("kernelbase.dll");
    sysmod[2] = GetModuleHandleA("kernel32.dll");
    AddVectoredExceptionHandler(1, on_exception);
    SetUnhandledExceptionFilter(on_unhandled);
}

__attribute__((constructor)) static void sig_init(void)
{
    tls_chain = TlsAlloc();
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &main_thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
}

static void crt_signal(int sig)                              /* SIGABRT ...: the handler runs where raise() was called */
{
    Chain ch;
    CONTEXT c;
    RtlCaptureContext(&c);
    ch.n = unwind(&c, ch.f, MAX_FRAMES);
    TlsSetValue(tls_chain, &ch);
    siginfo_t si = {.si_signo = sig};
    if (acts[sig].sa_flags & SA_SIGINFO) acts[sig].sa_sigaction(sig, &si, NULL);
    else acts[sig].sa_handler(sig);
    TlsSetValue(tls_chain, NULL);
}

int sigaction(int sig, const struct sigaction *act, struct sigaction *old)
{
    int fault = sig == SIGSEGV || sig == SIGBUS || sig == SIGFPE || sig == SIGILL;
    int crt = sig == SIGABRT || sig == SIGTERM || sig == SIGINT;
    if (!fault && !crt && sig != SIGALRM) {
        win_complain("sigaction: signal %d is not implemented", sig);
        errno = EINVAL;
        return -1;
    }
    if (act && act->sa_flags & ~(SA_SIGINFO | SA_ONSTACK | SA_RESTART)) {
        win_complain("sigaction: flags %x are not implemented", act->sa_flags);
        errno = EINVAL;
        return -1;
    }
    if (old) *old = acts[sig];
    if (!act) return 0;
    acts[sig] = *act;
    if (crt) signal(sig, act->sa_handler == SIG_DFL || act->sa_handler == SIG_IGN ? act->sa_handler : crt_signal);
    else install();
    return 0;
}

int sigaltstack(const stack_t *ss, stack_t *old)
{
    (void)ss;
    if (old) *old = (stack_t){sig_stack, 0, sizeof sig_stack};
    return 0;
}

/* ------------------------------------------------------------------ SIGALRM */
static struct itimerval timer_it;
static HANDLE timer_ev;

static int may_hold_lock(const Chain *ch)                    /* the exe's own printf family locks the stream */
{
    if (!ch->n || !win_in_exe(ch->f[0])) return 1;
    for (int i = 0; i < ch->n && i < 12; i++) {
        const char *s = win_symbol(ch->f[i], NULL);
        if (s && (!strncmp(s, "__mingw_", 8) || !strncmp(s, "__pformat", 9))) return 1;
    }
    return 0;
}

static void alarm_deliver(void)
{
    static Chain ch;
    int safe = 0;
    ULONGLONG end = GetTickCount64() + 500;
    for (int k = 0; !safe && (!k || GetTickCount64() < end); k++) {
        if (k) Sleep(1);
        if (sig_owner) return;                               /* a fault is being reported */
        if (SuspendThread(main_thread) == (DWORD)-1) return;
        CONTEXT c;
        c.ContextFlags = CONTEXT_FULL;
        ch.n = GetThreadContext(main_thread, &c) ? unwind(&c, ch.f, MAX_FRAMES) : 0;
        safe = !may_hold_lock(&ch) && !sig_owner;
        if (!safe) ResumeThread(main_thread);
    }
    TlsSetValue(tls_chain, &ch);
    siginfo_t si = {.si_signo = SIGALRM};
    if (acts[SIGALRM].sa_flags & SA_SIGINFO) acts[SIGALRM].sa_sigaction(SIGALRM, &si, NULL);
    else if (acts[SIGALRM].sa_handler) acts[SIGALRM].sa_handler(SIGALRM);
    TlsSetValue(tls_chain, NULL);
    if (safe) ResumeThread(main_thread);
}

static DWORD tv_ms(struct timeval t) { return (DWORD)(t.tv_sec * 1000 + (t.tv_usec + 999) / 1000); }

static DWORD WINAPI timer_main(void *a)
{
    (void)a;
    DWORD wait = INFINITE;
    for (;;) {
        if (WaitForSingleObject(timer_ev, wait) == WAIT_OBJECT_0) {        /* setitimer: new values */
            wait = tv_ms(timer_it.it_value);
            if (!wait) wait = INFINITE;
            continue;
        }
        alarm_deliver();
        wait = tv_ms(timer_it.it_interval);
        if (!wait) wait = INFINITE;
    }
    return 0;
}

int setitimer(int which, const struct itimerval *it, struct itimerval *old)
{
    if (which != ITIMER_REAL) { win_complain("setitimer(%d) is not implemented", which); errno = EINVAL; return -1; }
    if (old) *old = timer_it;
    timer_it = *it;
    if (!timer_ev) {
        install();
        timer_ev = CreateEventA(NULL, FALSE, FALSE, NULL);
        HANDLE t = CreateThread(NULL, 0, timer_main, NULL, 0, NULL);
        if (!t) { errno = EAGAIN; return -1; }
        CloseHandle(t);
    }
    SetEvent(timer_ev);
    return 0;
}
