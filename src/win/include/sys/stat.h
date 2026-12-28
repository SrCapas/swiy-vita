/* sys/stat.h - Windows x64 layer: mkdir with a mode, stat that accepts "dir/". Build with -D_FILE_OFFSET_BITS=64. */
#ifndef WIN_SYS_STAT_H
#define WIN_SYS_STAT_H
#include_next <sys/stat.h>
#include <io.h>
#include <direct.h>
int win_mkdir(const char *path);
int win_stat(const char *path, struct stat *st);
#ifndef WIN_LAYER_IMPL
#define mkdir(path, ...) win_mkdir(path)
#define stat(path, st) win_stat(path, st)
#endif
#endif
