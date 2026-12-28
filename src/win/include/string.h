/* string.h - Windows x64 layer: + strsignal */
#ifndef WIN_STRING_H
#define WIN_STRING_H
#include_next <string.h>
char *strsignal(int sig);
#endif
