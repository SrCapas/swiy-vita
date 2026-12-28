/* stdlib.h - Windows x64 layer: + setenv, unsetenv, posix_memalign. posix_memalign's memory must NOT go to free() (win_posix.c). */
#ifndef WIN_STDLIB_H
#define WIN_STDLIB_H
#include_next <stdlib.h>
int posix_memalign(void **out, size_t align, size_t n);
int setenv(const char *name, const char *value, int overwrite);
int unsetenv(const char *name);
#endif
