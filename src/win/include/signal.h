/* signal.h - Windows x64 layer: sigaction on vectored exceptions, SIGALRM from a timer thread (win_signal.c). */
#ifndef WIN_SIGNAL_H
#define WIN_SIGNAL_H
#include_next <signal.h>
#include <stddef.h>
#include <sys/types.h>
#ifndef SIGBUS
#define SIGBUS 7
#endif
#ifndef SIGALRM
#define SIGALRM 14
#endif
typedef struct { int si_signo, si_code; void *si_addr; } siginfo_t;
typedef struct { void *ss_sp; int ss_flags; size_t ss_size; } stack_t;
struct sigaction {
    union { void (*h)(int); void (*a)(int, siginfo_t *, void *); } u_;
    unsigned long long sa_mask;
    int sa_flags;
};
#define sa_handler u_.h
#define sa_sigaction u_.a
#define SA_SIGINFO 4
#define SA_ONSTACK 0x08000000
#define SA_RESTART 0x10000000
int sigaction(int sig, const struct sigaction *act, struct sigaction *old);
/* accepted; fault handlers always run on the layer's own 1 MB stack */
int sigaltstack(const stack_t *ss, stack_t *old);
#endif
