/* unistd.h - Windows x64 layer: + pread, pwrite, sysconf(_SC_PAGESIZE) */
#ifndef WIN_UNISTD_H
#define WIN_UNISTD_H
#include_next <unistd.h>
#include <sys/types.h>
#ifndef _SC_PAGESIZE
#define _SC_PAGESIZE 30
#endif
ssize_t pread(int fd, void *dst, size_t n, long long off);
ssize_t pwrite(int fd, const void *src, size_t n, long long off);
long sysconf(int name);
#endif
