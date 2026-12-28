/* scar_ahead.h - code read into the shared cache a little before it runs: see scar_ahead.c */
#ifndef SCAR_AHEAD_H
#define SCAR_AHEAD_H
int scar_ahead_option(const char *name, const char *value);
void scar_ahead(int who, int k);
void scar_ahead_report(void);
#endif
