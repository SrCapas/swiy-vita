/* scar_ab.c - is an option worth it? Two runs of the open world never show the same street, so their times cannot be compared. Here the game
 * itself switches the option while the person plays: off, on, on, off, some seconds each, over and over. The order takes out what changes
 * slowly (walking into a heavier street). One line "AB" in the log after each group of four, with the difference so far and its error.
 *
 *   --ab iop        the sound processor's step on another core (B) or waited for (A); goes with --iopc1 1
 *   --ab quick      --native-quick: smoke, sparks and letters four numbers at once (B) or one
 *   --ab cuts       --gpu-cuts 7 (B) or 4: sheets without fragments and meshes beyond the edges
 *   --ab think      --think-us 3000 (B) or 0: the limit of the people's thinking (scar_budget.c)
 *   --ab new        those three, a group of each in turn, a line and an error for each: which of what is new costs time, from one log. None of them changes the
 *                   picture, but for a colour or a place by a hair
 *   --ab-seconds N  real seconds of each part (5)
 *
 * Goes with --paced 0: otherwise a frame that is ready early waits, and the gain does not show. Where the frames take longer than 33 ms, the only groups that count,
 * --paced 1 will do too: next to nothing is waited for there.
 * Written against the interfaces of PS2RC (SandstoneDev, PS2RC licence; the Vita tree by Handsome-B). */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "scar_ab.h"
#include "scar_budget.h"
#include "scar_draw.h"

double hle_host_seconds(void);

enum { NONE, IOP, QUICK, CUTS, THINK, NEW, KINDS = NEW };
static const char *const names[] = {"", "iop", "quick", "cuts", "think", "new"};
#define SETTLE 8                                 /* frames not counted after a switch: caches, the list still being drawn */
#define LONGEST 0.25                             /* a longer frame is a load, not a street */
#define ENOUGH 33.3                              /* ms: a group whose mean is under it (menus, rooms) has nothing to gain and is not counted */
#define FEWEST 10                                /* frames: with less in one part the whole group is thrown away */

static int what, in_turn, iop_mode, asked;      /* in_turn: --ab new, what goes from QUICK to THINK; asked: the core has the step on another core and asks */
static double seconds = 5;
static int part = -1, frames;                    /* of the group: 0 off, 1 on, 2 on, 3 off */
static double began, last, sum[4];
static unsigned count[4];
static struct { unsigned left_out, thrown, light, groups; double all[2], diff, diff2; } tally[KINDS];       /* over the groups: the means of each side, the differences and their squares */

int scar_ab_option(const char *name, const char *v)
{
    if (!strcmp(name, "--ab-seconds")) { seconds = atof(v); if (!(seconds >= 1)) seconds = 1; return 1; }
    if (strcmp(name, "--ab")) return 0;
    what = NONE;
    for (int i = IOP; i <= NEW; i++) if (!strcmp(v, names[i])) what = i;
    if (!what) LOG("AB: --ab %s: not known (iop, quick, cuts, think, new): nothing is compared\n", v);
    in_turn = what == NEW;
    if (in_turn) what = QUICK;
    return 1;
}

/* the core asks at each vertical blank (only with --iopc1 1): 0 as it is, 1 the step beside the game, 2 the game waits for it */
int hle_pack_iopc1_mode(void) { asked = 1; return iop_mode; }

static void set(int on)
{
    if (what == IOP) iop_mode = on ? 1 : 2;
    else if (what == QUICK) scar_draw_option("--native-quick", on ? "1" : "0");
    else if (what == CUTS) scar_draw_option("--gpu-cuts", on ? "7" : "4");      /* 4 goes with each mesh, made once: it stays */
    else if (what == THINK) scar_budget_option("--think-us", on ? "3000" : "0");
}

static void line(int k, const char *when)
{
    const unsigned n = tally[k].groups;
    const double d = tally[k].diff / n, var = n > 1 ? (tally[k].diff2 - tally[k].diff * tally[k].diff / n) / (n - 1) : 0;
    LOG("AB %s %s: %u groups, off %.2f ms, on %.2f ms, difference %+.2f ms +- %.2f (two standard errors)%s; long frames left out %u, groups thrown away %u, light ones %u\n",
        names[k], when, n, tally[k].all[0] / n, tally[k].all[1] / n, d, 2 * sqrt((var > 0 ? var : 0) / n),
        n < 6 ? ", too few groups to tell" : "", tally[k].left_out, tally[k].thrown, tally[k].light);
}

static void group_end(void)
{
    if (what == IOP && !asked) { LOG("AB iop: the core never asked (--iopc1 1 is missing, or it has no thread for it): nothing is compared\n"); what = NONE; return; }
    for (int i = 0; i < 4; i++) if (count[i] < FEWEST) { tally[what].thrown++; return; }
    double m[4];
    for (int i = 0; i < 4; i++) m[i] = sum[i] * 1000 / count[i];
    const double off = (m[0] + m[3]) / 2, on = (m[1] + m[2]) / 2;
    if ((off + on) / 2 < ENOUGH) { tally[what].light++; return; }
    tally[what].all[0] += off; tally[what].all[1] += on;
    tally[what].diff += on - off; tally[what].diff2 += (on - off) * (on - off);
    tally[what].groups++;
    line(what, "so far");
}

void scar_ab_frame(void)
{
    if (!what) return;
    const double t = hle_host_seconds();
    if (part >= 0) {
        const double d = t - last;
        if (++frames > SETTLE) {
            if (d > LONGEST) tally[what].left_out++;
            else { sum[part] += d; count[part]++; }
        }
    }
    if (part < 0 || t - began >= seconds) {
        if (part == 3) {
            group_end();
            if (in_turn) { set(1); what = what == THINK ? QUICK : what + 1; }      /* the one before stays as it is played */
        }
        if (part < 0 || part == 3) { memset(sum, 0, sizeof sum); memset(count, 0, sizeof count); part = 0; }
        else part++;
        set(part == 1 || part == 2);
        frames = 0;
        began = t;
    }
    last = hle_host_seconds();                   /* the line in the log is not charged to the next frame */
}

void scar_ab_report(void) { for (int k = IOP; k < KINDS; k++) if (tally[k].groups) line(k, "whole run"); }
