/* sys/mman.h - Windows x64 layer: anonymous private mappings (win_posix.c). */
#ifndef WIN_MMAN_H
#define WIN_MMAN_H
#include <stddef.h>
#include <sys/types.h>
#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4
#define MAP_SHARED 1
#define MAP_PRIVATE 2
#define MAP_FIXED 0x10
#define MAP_ANONYMOUS 0x20
#define MAP_ANON MAP_ANONYMOUS
#define MAP_NORESERVE 0x4000                 /* address space only; pages are committed when touched */
#define MAP_FAILED ((void *)-1)
void *mmap(void *addr, size_t n, int prot, int flags, int fd, long long off);
int munmap(void *p, size_t n);               /* whole mappings only */
int mprotect(void *p, size_t n, int prot);
int mincore(void *p, size_t n, unsigned char *vec);   /* 1 = page committed and not a stack guard page */
#endif
