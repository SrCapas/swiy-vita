/* scar_fast.h - see scar_fast.c */
#ifndef SCAR_FAST_H
#define SCAR_FAST_H
extern int scar_fast_on;                       /* --fast 0: nothing is left out */
int scar_fast_option(const char *name, const char *value);
void scar_fast_look(const char *name, const char *value);      /* every option, before the others take theirs */
void scar_fast_report(void);
#endif
