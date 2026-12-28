/* scar_show.h - when a picture goes to the screen (--beside, src/scar_draw_gxm.c). Only the decision, so that it can be tried on a PC (tests/draw/test_show.c)
 *
 * PS2RC shows the picture every second blank of the screen, always the even ones: 30 times a second. A picture that is ready a moment after its blank waits for the next
 * one: the old one is seen for 66 ms, though the work took 34, and the one after may be lost. Here a picture goes to the screen at the first blank after it is ready,
 * but never sooner than two blanks after the last one. A late picture then costs one blank, and from there on there is room for the next ones: they wait for their turn.
 * The game's clock and its pace are not touched. */
#ifndef SCAR_SHOW_H
#define SCAR_SHOW_H
#include <stdint.h>
typedef struct {
    uint32_t blank, shown_at;               /* blanks so far; the one the last picture was on the screen from */
    uint32_t made, seen, made_at;           /* pictures made; the last one on the screen; the blank before the last was made */
    uint32_t shown, late, lost;             /* for the log: pictures on the screen, those three blanks or more after the last one, those never seen */
} ScarShow;
/* a blank came: 1 when the picture goes to the screen, to be seen from the next one on */
static inline int scar_show_blank(ScarShow *s)
{
    s->blank++;
    if (s->blank + 1 - s->shown_at < 2) return 0;
    return s->made != s->seen || s->blank - s->made_at > 6;           /* (a movie, a loading screen: no pictures of ours) */
}
/* a picture is ready: 1 when it goes to the screen, to be seen from the next blank on */
static inline int scar_show_made(ScarShow *s) { s->made++; s->made_at = s->blank; return s->blank + 1 - s->shown_at >= 2; }
/* it goes */
static inline void scar_show_done(ScarShow *s)
{
    const uint32_t n = s->made - s->seen, wait = s->blank + 1 - s->shown_at;
    if (n) { s->shown++; s->lost += n - 1; if (wait > 2 && wait < 30) s->late++; }
    s->seen = s->made;
    s->shown_at = s->blank + 1;
}
#endif
