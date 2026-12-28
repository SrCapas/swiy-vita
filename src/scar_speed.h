/* scar_speed.h - real time spent on each finished frame of the game, for the speed test on the Vita.
 *
 * Run it WITHOUT --paced: the core then skips the guest's idle time, so the time between two SwapBuffers is work, not
 * waiting. "at the blanks" is the part of the frame spent in SwapBuffers' wait: without --paced it is the sound processor's step,
 * the picture sent to the screen and the game's other threads; with --paced also the wait. Disc loads are included (they show in p99 / max). Lines "SPEED" in run.log, one per window of --speed
 * seconds of game time, and one for the whole run. Written against the interfaces of PS2RC (SandstoneDev). */
#ifndef SCAR_SPEED_H
#define SCAR_SPEED_H

extern int scar_speed_window;          /* seconds of game time per line; 0 = off */
extern int scar_speed_split;           /* 1: also time the graphics packets (adds two clock reads per packet) */

void scar_speed_frame(void);           /* after each SwapBuffers */
void scar_speed_blank(double s);       /* seconds spent at the vertical blanks a frame waits for */
void scar_speed_gfx_begin(void);
void scar_speed_gfx_end(void);
void scar_speed_report(void);

#endif
