/* scar_clean.h - see scar_clean.c */
#ifndef SCAR_CLEAN_H
#define SCAR_CLEAN_H
#include "hle.h"
int scar_clean_option(const char *name, const char *value);    /* 1: it was --clean */
int scar_clean_skin(R5900Ctx *c);                             /* the skin of 0x668920 (scar_p3d.c). 0: not done */
void scar_clean_report(void);
#endif
