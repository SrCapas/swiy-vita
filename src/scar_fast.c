/* scar_fast.c - around some of the game's functions: work left out that nobody would see, and a hole in one of its lists closed. The functions themselves are the game's own,
 * from the user's copy (GUEST_FN): what is here only decides whether they are called, or looks after them.
 *
 * hooks.def: HOOK(0044eb90, scar_thing_add) HOOK(0044ea00, scar_thing_place) HOOK(004ea4d0, scar_old_volume)
 *            HOOK(00641150, scar_unseen_copy) HOOK(00657780, scar_unseen_glow) HOOK(004f8280, scar_unseen_shadows)
 *
 * --fast 0: nothing is left out. Written against the interfaces of PS2RC (SandstoneDev). */
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "scar_draw.h"
#include "scar_fast.h"

int scar_fast_on = 1;
static int unseen_on = 1, wanted, shadows = 1;                       /* shadows: as scar_p3d.c's */
static uint64_t n_unseen;
static float still = 0.5f;                                           /* --still: see scar_old_volume */
void scar_fast_look(const char *name, const char *v)
{
    if (!strcmp(name, "--p3d-dump")) wanted = 1;                      /* a recording has all of the chain */
    if (!strcmp(name, "--native-shadows")) shadows = atoi(v);
}
int scar_fast_option(const char *name, const char *v)
{
    if (!strcmp(name, "--unseen")) { unseen_on = !atoi(v); return 1; }
    if (!strcmp(name, "--still")) { still = (float)atof(v); return 1; }
    if (strcmp(name, "--fast")) return 0;
    scar_fast_on = atoi(v);
    return 1;
}

/* n bytes of the game's memory; NULL: not plain memory (the scratchpad, registers): left to the game's own code */
static inline void *plain_of(uint8_t *ram, uint32_t a, uint32_t n)
{
    if (a >> 28 == 7 || a & 3) return NULL;
    a &= HLE_RAM_SIZE - 1;
    return a < 0x1000 || a > HLE_RAM_SIZE - n ? NULL : ram + a;
}
static inline void *plain(uint32_t a, uint32_t n) { return plain_of(hle_ram, a, n); }
/* The small things of the street stand in one list, 24 bytes each, and each piece of the city names its own by where they start and how many there are. The loader
   adds a piece's things one by one, and the game's thread may come between two of them with a thing of its own (0044ea00). The first piece's last things then stand
   after the other's, outside the range that names them, and inside it stand the other's: when a street goes, places are given back to the wrong kind, the list of
   free places breaks and the game writes over its own memory. The game's own code has this hole too. Here a thing always goes to the end of its own piece: the ones
   after it move up by one, as 00450d80 moves them down when a piece goes. */
#define THINGS 0xF46090u
static uint64_t n_between;
static int32_t things_word(uint32_t a) { int32_t v; memcpy(&v, hle_ram + THINGS + a, 4); return v; }
static void things_put(uint32_t a, int32_t v) { memcpy(hle_ram + THINGS + a, &v, 4); HLE_NOTE(hle_ram + THINGS + a, 4); }
static void thing_added(uint32_t piece, int32_t count)
{
    int16_t g, r[2], s;
    memcpy(&g, plain(piece + 44, 2), 2);
    if (g < 0 || g >= 255 || things_word(9476) != count + 1) return;
    memcpy(r, hle_ram + THINGS + 2352 + 20 * g + 12, 4);
    const int32_t at = r[0] + r[1] - 1;                               /* its count has the new one already */
    if (r[0] < 0 || r[1] < 1 || at >= count) return;                  /* it is at the end: nothing came between */
    uint8_t *const list = plain((uint32_t)things_word(9472), 24u * (uint32_t)(count + 1));
    if (!list) return;
    uint8_t one[24];
    memcpy(one, list + 24 * count, 24);
    memmove(list + 24 * (at + 1), list + 24 * at, 24u * (uint32_t)(count - at));
    memcpy(list + 24 * at, one, 24);
    HLE_NOTE(list + 24 * at, 24u * (uint32_t)(count + 1 - at));
    for (int k = 0; k < 255; k++) {                                   /* the pieces after it, the unfinished hole and the place where the look around goes on */
        const uint32_t q = 2352 + 20 * (uint32_t)k + 12;
        memcpy(&s, hle_ram + THINGS + q, 2);
        if (k == g || s < at || s < r[0]) continue;
        s++;
        memcpy(hle_ram + THINGS + q, &s, 2); HLE_NOTE(hle_ram + THINGS + q, 2);
    }
    if (things_word(9668) >= at) { things_put(9668, things_word(9668) + 1); things_put(9672, things_word(9672) + 1); }
    if (things_word(9480) > at) things_put(9480, things_word(9480) + 1);
    n_between++;
}
void GUEST_FN(scar_thing_add)(R5900Ctx *c);
HLE_FN(scar_thing_add)
{
    const uint32_t piece = c->r[5].w[0]; const int32_t count = things_word(9476);
    GUEST_FN(scar_thing_add)(c);
    thing_added(piece, count);
}
void GUEST_FN(scar_thing_place)(R5900Ctx *c);
HLE_FN(scar_thing_place)
{
    const uint32_t piece = c->r[5].w[0]; const int32_t count = things_word(9476);
    GUEST_FN(scar_thing_place)(c);
    thing_added(piece, count);
}

/* Work for the PS2's graphics chips alone, once a frame, that nothing drawn natively is made from: a copy of the picture (0x641150) and the glow made from it
   by hundreds of small sprites (0x657780: 5% of a frame in the mansion's garden, next to nothing in the streets); without shadows (--native-shadows 0) also the volumes of the things of the streets
   (0x4f8280: choosing, making and sending them). As the effects of scar_p3d.c, they are left out. Told by the PC's lists of draws: the same with and
   without them. --unseen 1 or --fast 0: made all the same. Whoever draws the glow natively takes its hook out of here */
static int unseen(int is_shadow)
{
    if (!scar_fast_on || !unseen_on || wanted || !scar_draw_on || scar_draw_skip != 1 || (is_shadow && shadows)) return 0;
    n_unseen++;
    return 1;
}
#define UNSEEN(name, is_shadow) \
    void GUEST_FN(name)(R5900Ctx *c); \
    HLE_FN(name) { if (!unseen(is_shadow)) GUEST_FN(name)(c); }
UNSEEN(scar_unseen_copy, 0)
UNSEEN(scar_unseen_glow, 0)
UNSEEN(scar_unseen_shadows, 1)

/* The volumes of the things that stand still are kept, and once a frame the game throws the oldest one away (0x4ea4d0), to be made again for where the sun is by then:
   as it goes by the clock's milliseconds and stamps them in seconds, also while the clock stands, the same volume from the same light, frame after frame (measured on
   the PC: four times the work of a person's). Here those whose light is still where it is now count as new: only one that would come out another is made again.
   --still 0: as the game does. --still N: for N thousandths of a radian, 0.5 (5 mm at 10 m) without it */
static uint64_t n_kept;
void GUEST_FN(scar_old_volume)(R5900Ctx *c);
HLE_FN(scar_old_volume)
{
    const uint32_t me = c->r[4].w[0], ra = c->r[31].w[0], n = plain_of(c->ram, me, 0x170) ? (gw(me + 16) - gw(me + 12)) / 4 : 0;
    const uint32_t *list = n && n < 4096 ? plain_of(c->ram, gw(me + 12), 4 * n) : NULL;
    if (scar_fast_on && still > 0 && list) {
        rc_dispatch(c, 0x4E86D0);                                     /* (me): the light that throws shadows, only read */
        const uint32_t sun = c->r[2].w[0];
        const float *to = plain_of(c->ram, sun, 0x60) ? plain_of(c->ram, sun + 0x54, 12) : NULL;
        const uint32_t now = gw(me + 48);
        if (to && hle_ram[(sun + 13) & (HLE_RAM_SIZE - 1)] == 1)
            for (uint32_t k = 0; k < n; k++) {
                uint8_t *thing = plain_of(c->ram, list[k], 0x90);
                float was[3], off = 0;
                if (!thing || !gw(list[k] + 0x40)) continue;
                memcpy(was, thing + 0x50, 12);
                for (int j = 0; j < 3; j++) off += (was[j] - to[j]) * (was[j] - to[j]);
                const uint32_t before = now ? now - 1 : 86399999;      /* (a clock that jumped and stands: the light follows only after the stamp) */
                if (off <= still * still * 1e-6f) { memcpy(thing + 0x88, &now, 4); HLE_NOTE(thing + 0x88, 4); n_kept++; }
                else if (gw(list[k] + 0x88) == now) { memcpy(thing + 0x88, &before, 4); HLE_NOTE(thing + 0x88, 4); }
            }
        c->r[4].d[0] = (uint64_t)(int64_t)(int32_t)me;
        c->r[31].d[0] = (uint64_t)(int64_t)(int32_t)ra;
    }
    GUEST_FN(scar_old_volume)(c);
}

void scar_fast_report(void)
{
    LOG("FAST: %llu volumes of still things kept, their light had not moved\n", (unsigned long long)n_kept);
    LOG("FAST: %llu times work that nobody would see was left out\n", (unsigned long long)n_unseen);
    LOG("FAST: %llu small things of the street put back beside their own\n", (unsigned long long)n_between);
}