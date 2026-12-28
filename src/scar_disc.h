/* scar_disc.h - see scar_disc.c */
#ifndef SCAR_DISC_H
#define SCAR_DISC_H
#include "hle.h"
double hle_host_seconds(void);
int scar_disc_option(const char *name, const char *value);
void scar_disc_report(void);
double scar_disc_spent(void);          /* ms the game stood still for the disc since the start */
void scar_disc_window(void);           /* at the end of a SPEED line: what the window read, and for how long the game stood still */
int scar_disc_start(R5900Ctx *c, uint32_t lsn, uint32_t n, uint8_t *to);
void scar_disc_stopped(uint32_t n, double t);
#endif
