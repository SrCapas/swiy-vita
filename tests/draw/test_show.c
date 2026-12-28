/* The decision of src/scar_show.h against the old way (every second blank), with the times of pictures from the CPU's model or made up.
     cc -O2 -Isrc -o /tmp/test_show tests/draw/test_show.c && /tmp/test_show [FILE.ser SCALE LISTS CORE]
   FILE.ser (tools/profile-cpu/model.c): a line a frame, the ms of the game, its helper, the picture's first hand, the second, the code brought near.
   LISTS: the ms to give a list to the GPU, not in the model; CORE: whose, 1 the first hand's or 2 */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "scar_show.h"
#define BLANK (1000 / 59.94)
typedef struct { double at; } Ready;
static double ready[100000];
static int n;
/* frames of these lengths, each at least two blanks after the last one started */
static double t;
static void add(double game, double picture)
{
    const double len = game > picture ? game : picture, end = t + len, pace = (floor(t / BLANK) + 2) * BLANK + .01;
    ready[n++] = t + picture;
    t = end > pace ? end : pace;
}
typedef struct { int shown, twice, dropped, longest; } Got;
static Got old_way(void)
{
    Got g = {0};
    int i = 0, last = 0, since = 0;
    for (int b = 1; b * BLANK < ready[n - 1]; b++) {
        while (i < n && ready[i] <= b * BLANK) i++;
        since++;
        if (b & 1) continue;
        if (!i) continue;
        if (i == last) { g.twice++; continue; }
        if (last && since > g.longest) g.longest = since;
        if (last) g.dropped += i - last - 1;
        since = 0; g.shown++; last = i;
    }
    return g;
}
static Got new_way(void)
{
    Got g = {0};
    ScarShow s = {0};
    int i = 0, first = 1;
    uint32_t on = 0;
#define GOES() do { const int fresh = s.made != s.seen; const uint32_t was = on; scar_show_done(&s); on = s.shown_at; if (fresh) { \
        assert(first || on - was >= 2); if (!first && (int)(on - was) > g.longest) g.longest = (int)(on - was); first = 0; g.shown++; } } while (0)
    for (int b = 1; b * BLANK < ready[n - 1]; b++) {
        for (; i < n && ready[i] < b * BLANK; i++) if (scar_show_made(&s)) GOES();
        if (scar_show_blank(&s)) GOES();
    }
    g.dropped = (int)s.lost; g.twice = (int)s.late;
    return g;
}
static void tell(const char *name)
{
    const Got a = old_way(), b = new_way();
    const double sec = ready[n - 1] / 1000;
    printf("%-34s old %.1f a second, longest %d blanks, lost %d | new %.1f, longest %d, lost %d, %d late\n", name, a.shown / sec, a.longest, a.dropped, b.shown / sec, b.longest, b.dropped, b.twice);
    assert(b.shown + 3 >= a.shown);
    n = 0; t = .1;
}
static double some(double a, double b) { return a + (b - a) * rand() / RAND_MAX; }
int main(int c, char **v)
{
    t = .1;
    if (c > 1) {
        FILE *f = fopen(v[1], "r");
        const double k = c > 2 ? atof(v[2]) : 1, lists = c > 3 ? atof(v[3]) : 0, one = c > 4 && atoi(v[4]) == 1 ? lists : 0;
        double r[6]; int skip = 0;
        while (f && fscanf(f, "%lf%lf%lf%lf%lf%lf", r, r + 1, r + 2, r + 3, r + 4, r + 5) == 6) {
            for (int j = 1; j < 6; j++) r[j] *= k;
            if (r[3] < 9 && r[4] < 6) skip = 60;
            if (skip) { skip--; continue; }
            add(r[1], fmax(r[3] + one, r[2] + r[4] + r[5] + lists - one));
        }
        if (n > 2) tell(v[1]);
        return 0;
    }
    srand(1);
    for (int i = 0; i < 3000; i++) add(24, 27); tell("all in time");
    for (int i = 0; i < 3000; i++) add(24, some(31, 35)); tell("pictures of 31 to 35 ms");
    for (int i = 0; i < 3000; i++) add(24, i % 20 ? 27 : 36); tell("one in 20 of 36 ms");
    for (int i = 0; i < 3000; i++) add(i % 20 ? 27 : 45, 25); tell("the game: one in 20 of 45 ms");
    for (int i = 0; i < 3000; i++) add(some(36, 44), 25); tell("the game slower than 30");
    for (int i = 0; i < 3000; i++) add(some(15, 60), some(15, 45)); tell("anything");
    return 0;
}
