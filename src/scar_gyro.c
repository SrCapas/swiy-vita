/* scar_gyro.c - looking and aiming by moving the console, added to the right stick. OFF unless the player turns it on: L + R + up on the directional
 * buttons. While it is on, L + R + up (or right) makes it more sensitive and L + R + down (or left) less, and down from the first step turns it off:
 * five steps, shown for a moment on the screen (scar_draw_level). Both choices are kept in the data folder (gyro.txt: on, percent).
 *   --gyro 0|1        for this run, whatever the file says
 *   --gyro-speed N    percent, the same: 100 is one radian a second for half of the stick's way
 *   --gyro-invert N   1 up and down, 2 left and right, 3 both */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "scar_draw.h"
#include "scar_gyro.h"
#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#include <psp2/motion.h>
#define FILE_NAME VITA_DATA_DIR "/gyro.txt"
#endif

#define LEVELS 5
static const int level_speed[LEVELS] = {100, 150, 200, 300, 400};     /* 100 was the only one: the console had to be turned too far */
#define NORMAL 200
static int on = -1, speed, invert;                                    /* speed 0: not chosen yet */
#define LR 0x0C00                                                     /* L1 + R1, and with them: */
#define UP 0x0010
#define RIGHT 0x0020
#define DOWN 0x0040
#define LEFT 0x0080

int scar_gyro_option(const char *name, const char *v)
{
    if (!strcmp(name, "--gyro")) on = atoi(v) != 0;
    else if (!strcmp(name, "--gyro-speed")) { speed = atoi(v); if (speed < 10) speed = 10; if (speed > 1000) speed = 1000; }
    else if (!strcmp(name, "--gyro-invert")) invert = atoi(v);
    else return 0;
    return 1;
}

static int level(void)                                                /* the step nearest to the speed */
{
    int k = 0;
    for (int j = 1; j < LEVELS; j++) if (abs(level_speed[j] - speed) < abs(level_speed[k] - speed)) k = j;
    return k;
}

#ifdef __vita__
static int looked;                                                    /* at the file */
static void keep(void)
{
    FILE *f = fopen(FILE_NAME, "w");
    if (f) { fprintf(f, "%d %d\n", on > 0, speed); fclose(f); }
}
#endif

/* the stick's place + the turn, in radians a second. The stick's middle is a dead zone in the game: a small turn starts at its edge.
   A turn faster than the stick can say is not lost: what is over its end waits in *rest (stick x seconds) and is given in the next moments, never more
   than REST seconds of a full stick, so that the view stops with the hands */
#define REST 0.1f
static uint8_t moved(uint8_t stick, float turn, float dt, float *rest)
{
    const float still = 0.03f, edge = 24, v = turn < 0 ? -turn : turn;
    float add = v < still ? 0 : (v - still) * 64 * (float)speed / 100;
    if (turn < 0) add = -add;
    if (add * *rest < 0) *rest = 0;                                   /* turned back: at once */
    if (add == 0 && *rest == 0) return stick;
    const float own = (float)stick - 128, owed = dt > 0 ? *rest / dt : 0, want = add + owed;
    float to = own + want;
    if (own > -edge && own < edge) to += want < 0 ? -edge : edge;
    const float got = to < -128 ? -128 : to > 127 ? 127 : to;
    float left = (to - got) * dt;
    if (left > REST * 127) left = REST * 127;
    if (left < -REST * 127) left = -REST * 127;
    *rest = left;
    return (uint8_t)(got + 128);
}

void scar_gyro(uint16_t *m, uint8_t sticks[4])
{
    static uint16_t held;
#ifdef __vita__
    static int started;
    if (!looked) {
        int file_on = 0, file_speed = 0;
        FILE *f = fopen(FILE_NAME, "r");
        looked = 1;
        if (f) { if (fscanf(f, "%d %d", &file_on, &file_speed) < 1) file_on = 0; fclose(f); }      /* (older versions wrote only the first) */
        if (on < 0) on = file_on != 0;
        if (!speed && file_speed >= 10 && file_speed <= 1000) speed = file_speed;
    }
#endif
    if (!speed) speed = NORMAL;
    const uint16_t ours = on > 0 ? UP | DOWN | LEFT | RIGHT : UP, now = (*m & LR) == LR ? *m & ours : 0, pressed = now & (uint16_t)~held;
    held = now;
    if (pressed) {
        const int k = level() + (pressed & (UP | RIGHT) ? 1 : -1);
        if (on <= 0) on = 1;                                          /* at the step it was left at */
        else if (k < 0) { if (pressed & DOWN) on = 0; }
        else speed = level_speed[k >= LEVELS ? LEVELS - 1 : k];
        LOG("GYRO: %s, %d%%\n", on > 0 ? "on" : "off", speed);
        scar_draw_level(on > 0 ? level() + 1 : 0, LEVELS);
#ifdef __vita__
        keep();
#endif
    }
    if (now) *m &= (uint16_t)~(LR | now);
#ifdef __vita__
    static float rest[2];
    static SceInt64 before;
    if (on != started) {
        const int e = on ? sceMotionStartSampling() : sceMotionStopSampling();
        if (e < 0) LOG("GYRO: the sensor answers %08x\n", (unsigned)e);
        started = on;
        rest[0] = rest[1] = 0;
    }
    SceMotionState s;
    if (on && sceMotionGetState(&s) >= 0) {
        const SceInt64 t = sceKernelGetProcessTimeWide();
        float dt = (float)(t - before) / 1000000;                     /* since the pad was last asked for */
        before = t;
        if (!(dt > 0) || dt > 0.25f) { dt = 0; rest[0] = rest[1] = 0; }
        sticks[0] = moved(sticks[0], invert & 2 ? s.angularVelocity.y : -s.angularVelocity.y, dt, &rest[0]);       /* turned to the left: the view goes left */
        sticks[1] = moved(sticks[1], invert & 1 ? s.angularVelocity.x : -s.angularVelocity.x, dt, &rest[1]);       /* the upper edge towards the player: up */
    }
#else
    (void)sticks; (void)moved;
#endif
}
