/* scar_cores.h - what this Vita gives the game: the fourth core, a faster clock */
#ifndef SCAR_CORES_H
#define SCAR_CORES_H
int scar_cores_option(const char *name, const char *value);
int scar_core4(void);                  /* 1: a thread of the game may run on the fourth core (a plugin such as CapUnlocker) */
int scar_core4_or(int mask);           /* the fourth core's mask if it is open, else this one */
int scar_cpu_mhz(void);                /* measured now (some 0.1 ms), 0 on the PC */
#endif
