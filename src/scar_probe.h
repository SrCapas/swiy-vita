/* scar_probe.h - which functions the time goes to, measured on the console. Off unless asked for.
 *
 *  --probe-pc FROM-TO    seconds of game time: a thread on another core notes the marks of the running functions every few
 *                        milliseconds -> stacks.txt, one line per sample, innermost first (read by tools/stack_zones.py)
 *
 * Only in a measuring build (Build-Ps2rc.ps1 -Tags, see scar_tag.h), which is slower than the normal one: use it for the
 * shares, never for the speed. */
#ifndef SCAR_PROBE_H
#define SCAR_PROBE_H

int scar_probe_option(const char *name, const char *value);   /* 1: it was the option above */
void scar_probe_now(void);             /* ten seconds of samples from now on (measuring builds) */
void scar_probe_frame(void);                                  /* game thread, once per finished frame */
void scar_probe_report(void);                                 /* end of the run */

#endif
