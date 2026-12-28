/* ucontext.h - Windows x64 layer: real coroutine contexts (win_ctx.S). The register block's offsets are used there. */
#ifndef WIN_UCONTEXT_H
#define WIN_UCONTEXT_H
#include <signal.h>
#include <stdint.h>

typedef struct {
    uint64_t rbx, rbp, rsi, rdi, r12, r13, r14, r15;         /*   0 */
    uint64_t rsp, rip;                                       /*  64 */
    uint32_t mxcsr, fpucw;                                   /*  80 */
    uint64_t stack_base, stack_limit, stack_dealloc;         /*  88: the thread block's (TEB) stack bounds */
    uint64_t pad_[2];
    uint8_t xmm[10][16];                                     /* 128: xmm6-xmm15 */
} mcontext_t;                                                /* 288 */

typedef struct ucontext_t {
    mcontext_t uc_mcontext;
    stack_t uc_stack;
    struct ucontext_t *uc_link;
} ucontext_t;

int getcontext(ucontext_t *u) __attribute__((returns_twice));
int setcontext(const ucontext_t *u);
int swapcontext(ucontext_t *save, const ucontext_t *load);
/* argc must be 0 (anything else stops the program with a message) */
void makecontext(ucontext_t *u, void (*fn)(void), int argc, ...);
#endif
