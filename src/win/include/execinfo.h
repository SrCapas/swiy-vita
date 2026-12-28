/* execinfo.h - Windows x64 layer: backtrace by the .pdata unwind tables, names from the program's own COFF symbols.
 * Inside a signal handler of this layer backtrace() gives the interrupted / faulting code's chain. */
#ifndef WIN_EXECINFO_H
#define WIN_EXECINFO_H
int backtrace(void **frames, int max);
char **backtrace_symbols(void *const *frames, int n);
#endif
