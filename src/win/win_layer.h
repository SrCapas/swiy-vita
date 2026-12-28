/* win_layer.h - what the files of the Windows layer (src/win) share. Not included by the core. */
#ifndef WIN_LAYER_H
#define WIN_LAYER_H
#include <stddef.h>
#include <stdint.h>
/* prints "WINLAYER: ..." on stderr and returns (for calls that then fail with errno) */
void win_complain(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* the same, then ends the process with code 70 */
void win_die(const char *fmt, ...) __attribute__((noreturn, format(printf, 1, 2)));
/* an access violation at `a` inside a MAP_NORESERVE mapping whose page is not committed yet: commit it; 1 = retry */
int win_lazy_commit(void *a);
/* prepares [sp, sp+size) as a stack that grows by guard pages; gives the thread-block bounds */
void win_stack_prepare(void *sp, size_t size, uint64_t *base, uint64_t *limit, uint64_t *dealloc);
/* symbols of this program: builds the table (once); looks one up without allocating */
void win_symbols_load(void);
const char *win_symbol(const void *pc, void **start);
int win_in_exe(const void *pc);
#endif
