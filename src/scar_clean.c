/* scar_clean.c - lends the plain C functions of clean_math.c to the game: takes the numbers from where the game keeps them, calls the function, and puts the
 * result where the game expects it. No calculation is here. clean_math.c was written from the descriptions in docs/clean/, by an author who has not seen the
 * game's code. Whatever is not plain memory, or not finite, goes to the converted function (GUEST_FN).
 *
 * --clean N   a sum: 1 matrices and points, 2 what the camera sees, 4 skeletons, 8 animation, 16 what stands behind a wall, 32 the skin of a shadow, 64 the
 *             volume of a shadow, 128 the kinds of objects (nothing of clean_math.c: the converted function's own answers, remembered),
 *             256 which things a box touches, 512 the moves of a character (as 128: answers remembered),
 *             1024 the small reads of the loader. Default: all. 0: the converted functions.
 * SCAR_CHECK_CLEAN (tests, on the PC): every call is done both ways and compared.
 * Written against the interfaces of PS2RC (SandstoneDev). */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "clean_math.h"
#include "scar_draw.h"
#include "scar_clean.h"
#ifdef SCAR_BESIDE
#include "scar_ahead.h"
#define TURNS (*c->backedges)
#define NOTED(p, n) hle_note(c->marks, (uintptr_t)(p), n)
#else
#define TURNS hle_backedge_count
#define NOTED(p, n) ((void)0)
#endif

enum { MATRICES = 1, VIEW = 2, BONES = 4, TRACKS = 8, WALLS = 16, SKIN = 32, VOLUME = 64, KINDS = 128, TOUCH = 256, MOVES = 512, TAKES = 1024 };
static int on = 2047;
#ifdef SCAR_BESIDE
#define SIDE hle_side()
#else
#define SIDE 0
#endif
int scar_clean_option(const char *name, const char *v)
{
    if (strcmp(name, "--clean")) return 0;
    on = atoi(v);
    return 1;
}

/* n bytes of the game's memory; NULL: not plain memory */
static inline void *at(R5900Ctx *c, uint32_t a, uint32_t n)
{
    if (a >> 28 == 7 || a & 3) return NULL;
    a &= HLE_RAM_SIZE - 1;
    return a < 0x1000 || n > HLE_RAM_SIZE - 0x1000 || a > HLE_RAM_SIZE - n ? NULL : c->ram + a;
}
static inline uint32_t word(const void *p, uint32_t o) { uint32_t v; memcpy(&v, (const uint8_t *)p + o, 4); return v; }
static inline float real(const void *p, uint32_t o) { float v; memcpy(&v, (const uint8_t *)p + o, 4); return v; }
static inline int finite4(const float v[4]) { const float z = v[0] * 0 + v[1] * 0 + v[2] * 0 + v[3] * 0; return z == 0; }
/* the game's clock goes by the rounds of its loops: n of them */
static inline void rounds(R5900Ctx *c, uint32_t n, uint32_t pc) { if (TURNS + n < RC_BACKEDGE_PERIOD) TURNS += n; else for (; n; n--) RC_BACKEDGE_AT(c, pc); }

#ifdef SCAR_CHECK_CLEAN
static struct { const char *name; uint64_t calls, off; float most; } seen[16];
static void differ(int k, const char *name, const float *mine, const float *its, int n)
{
    float d = 0;
    for (int i = 0; i < n; i++) { const float e = fabsf(mine[i] - its[i]) / (1 + fabsf(its[i])); if (!(e <= d)) d = e; }
    seen[k].name = name; seen[k].calls++;
    if (!(d <= 1e-4f) && seen[k].off++ < 5) LOG("CLEAN: %s differs by %g\n", name, d);
    if (!(d <= seen[k].most)) seen[k].most = d;
}
#define GIVE(k, name, fn, o, v, n) do { GUEST_FN(fn)(c); differ(k, name, v, (const float *)(const void *)(o), n); } while (0)
#else
#define GIVE(k, name, fn, o, v, n) do { memcpy(o, v, 4 * (n)); NOTED(o, 4 * (n)); } while (0)
#endif
static uint32_t n_skins, n_volumes, n_touch, n_left;                   /* the last: skins and volumes left to the converted functions */
void scar_clean_report(void)
{
    LOG("scar clean: %u skins and %u volumes of shadows, %u boxes; %u left to the game\n", n_skins, n_volumes, n_touch, n_left);
#ifdef SCAR_CHECK_CLEAN
    for (int k = 0; k < 16; k++) if (seen[k].name) LOG("CLEAN: %s: %llu calls, %llu apart, the most %g\n", seen[k].name, (unsigned long long)seen[k].calls, (unsigned long long)seen[k].off, seen[k].most);
#endif
}

/* ---- matrices and points: (out, second, first); (matrix, point, out) */
void GUEST_FN(scar_clean_product)(R5900Ctx *c);
HLE_FN(scar_clean_product)
{
    float *o = at(c, c->r[4].w[0], 64), v[16];
    const float *b = at(c, c->r[5].w[0], 64), *a = at(c, c->r[6].w[0], 64);
    if (!(on & MATRICES) || !o || !a || !b || !clean_matrix_product(v, a, b)) { GUEST_FN(scar_clean_product)(c); return; }
    GIVE(0, "product", scar_clean_product, o, v, 16);
}
void GUEST_FN(scar_clean_point)(R5900Ctx *c);
HLE_FN(scar_clean_point)
{
    const float *m = at(c, c->r[4].w[0], 64), *p = at(c, c->r[5].w[0], 12);
    float *o = at(c, c->r[6].w[0], 12), v[3];
    if (!(on & MATRICES) || !m || !p || !o || !clean_point_transform(v, m, p)) { GUEST_FN(scar_clean_point)(c); return; }
    GIVE(1, "point", scar_clean_point, o, v, 3);
}
void GUEST_FN(scar_clean_point4)(R5900Ctx *c);                        /* the fourth number goes along */
HLE_FN(scar_clean_point4)
{
    const float *m = at(c, c->r[4].w[0], 64), *p = at(c, c->r[5].w[0], 16);
    float *o = at(c, c->r[6].w[0], 16), v[4];
    if (!(on & MATRICES) || !m || !p || !o || !clean_point_transform(v, m, p)) { GUEST_FN(scar_clean_point4)(c); return; }
    memcpy(v + 3, p + 3, 4);
    GIVE(2, "point4", scar_clean_point4, o, v, 4);
}

/* ---- what the camera sees: (view, sphere); (view, point), the radius in f12. The view: near and far at +28, the sides from +44 on */
static int in_view(R5900Ctx *c, uint32_t view, const float *p, float r, int *yes)
{
    const uint8_t *w = at(c, view, 76);
    CleanView v;
    if (!(on & VIEW) || !w || !p) return 0;
    const float all[4] = {p[0], p[1], p[2], r};
    if (!finite4(all)) return 0;
    memcpy(&v.near_z, w + 28, 8);
    memcpy(v.side, w + 44, 32);
    *yes = clean_sphere_in_view(&v, p, r);
    return 1;
}
#ifdef SCAR_CHECK_CLEAN
#define SEEN(k, name, fn) do { const float mine = (float)yes; GUEST_FN(fn)(c); const float its = (float)c->r[2].w[0]; static int said; if (mine != its && said++ < 5) LOG("CLEAN: %s: mine %g, the game's %g\n", name, mine, its); differ(k, name, &mine, &its, 1); } while (0)
#else
#define SEEN(k, name, fn) (c->r[2].d[0] = yes)
#endif
void GUEST_FN(scar_clean_sphere)(R5900Ctx *c);
HLE_FN(scar_clean_sphere)
{
    const float *p = at(c, c->r[5].w[0], 16);
    int yes;
    if (!in_view(c, c->r[4].w[0], p, p ? p[3] : 0, &yes)) { GUEST_FN(scar_clean_sphere)(c); return; }
    SEEN(3, "sphere", scar_clean_sphere);
}
void GUEST_FN(scar_clean_ball)(R5900Ctx *c);
HLE_FN(scar_clean_ball)
{
    float r;
    int yes;
    memcpy(&r, &c->fpr[12].u, 4);
    if (!in_view(c, c->r[4].w[0], at(c, c->r[5].w[0], 12), r, &yes)) { GUEST_FN(scar_clean_ball)(c); return; }
    SEEN(4, "ball", scar_clean_ball);
}

/* ---- skeletons: +8 its description (+36: the parents), +16 the result, +20 turns, +28 bones, +29 bit 0 and +44 bit 2: something to be done, +36 own matrices */
void GUEST_FN(scar_clean_bones)(R5900Ctx *c);
HLE_FN(scar_clean_bones)                                              /* (skeleton, place or 0) */
{
    uint8_t *me = at(c, c->r[4].w[0], 48);
    const uint32_t place_ = c->r[5].w[0];
    if (!(on & BONES) || !me) { GUEST_FN(scar_clean_bones)(c); return; }
    const uint32_t n = me[28];
    if (!place_ && !(me[29] & 1)) return;
    const uint8_t *about = at(c, word(me, 8), 40);
    float *o = at(c, word(me, 16), 64 * n);
    const float *own = at(c, word(me, 36), 64 * n), *place = place_ ? at(c, place_, 64) : NULL;
    const uint16_t *parent = about ? at(c, word(about, 36), 2 * n) : NULL;
#ifdef SCAR_CHECK_CLEAN
    static float mine[256][16];
    if (!n || !o || !own || !parent || (place_ && !place) || !clean_skeleton(mine, (const float (*)[16])own, parent, (int)n, place)) { GUEST_FN(scar_clean_bones)(c); return; }
    GIVE(5, "bones", scar_clean_bones, o, mine[0], 16 * (int)n);
#else
    if (!n || !o || !own || !parent || (place_ && !place) || !clean_skeleton((float (*)[16])o, (const float (*)[16])own, parent, (int)n, place)) { GUEST_FN(scar_clean_bones)(c); return; }
    NOTED(o, 64 * n);
    me[29] &= ~1; NOTED(me + 29, 1);
    rounds(c, n - 1, 0x681830);
#endif
}
void GUEST_FN(scar_clean_turned)(R5900Ctx *c);
HLE_FN(scar_clean_turned)                                             /* (skeleton): its turns into its own matrices */
{
    uint8_t *me = at(c, c->r[4].w[0], 48);
    if (!(on & BONES) || !me || !(me[44] & 4) || !me[28]) { GUEST_FN(scar_clean_turned)(c); return; }
    const uint32_t n = me[28];
    const float *q = at(c, word(me, 20), 16 * n);
    float *o = at(c, word(me, 36), 64 * n);
    if (!q || !o) { GUEST_FN(scar_clean_turned)(c); return; }
#ifdef SCAR_CHECK_CLEAN
    static float mine[256][16];
    memcpy(mine, o, 64 * n);
    clean_turns(mine, (const float (*)[4])q, (int)n);
    GIVE(6, "turned", scar_clean_turned, o, mine[0], 16 * (int)n);
#else
    clean_turns((float (*)[16])o, (const float (*)[4])q, (int)n);
    NOTED(o, 64 * n);
    me[44] &= ~4; me[29] |= 1; NOTED(me + 28, 17);
    rounds(c, n - 1, 0x681688);
#endif
}

/* ---- animation: (track, out), the time in f12. A track: +4 blend, +16 keys, +20 times, +24 values. The units and how near two turns have to be: the game's data */
static int track_at(R5900Ctx *c, CleanTrack *k, uint32_t size)
{
    const uint8_t *t = at(c, c->r[4].w[0], 28);
    if (!(on & TRACKS) || !t) return 0;
    k->keys = (int)word(t, 16);
    k->blend = word(t, 4) != 0;
    if (k->keys < 1 || k->keys > 32767) return 0;
    const uint32_t time = word(t, 20), key = word(t, 24);
    if (time & 1 || time >> 28 == 7 || key >> 28 == 7) return 0;
    k->time = (const int16_t *)(const void *)(c->ram + (time & (HLE_RAM_SIZE - 1)));
    k->key = c->ram + (key & (HLE_RAM_SIZE - 1));
    return (time & (HLE_RAM_SIZE - 1)) < HLE_RAM_SIZE - 2u * (uint32_t)k->keys && (key & (HLE_RAM_SIZE - 1)) < HLE_RAM_SIZE - size * (uint32_t)k->keys;
}
static inline float given(R5900Ctx *c, int32_t o) { const void *p = at(c, c->r[28].w[0] + (uint32_t)o, 4); return p ? real(p, 0) : 0; }
static inline float now(R5900Ctx *c) { float t; memcpy(&t, &c->fpr[12].u, 4); return t; }
void GUEST_FN(scar_clean_turn16)(R5900Ctx *c);
HLE_FN(scar_clean_turn16)
{
    CleanTrack k;
    float *o = at(c, c->r[5].w[0], 16), v[4];
#ifdef SCAR_BESIDE
    if (!hle_side()) scar_ahead(0, 14);
#endif
    if (!o || !track_at(c, &k, 6) || !clean_read_turn16(v, &k, now(c), given(c, -30948), given(c, -32360))) { GUEST_FN(scar_clean_turn16)(c); return; }
    GIVE(7, "turn16", scar_clean_turn16, o, v, 4);
}
void GUEST_FN(scar_clean_turn8)(R5900Ctx *c);
HLE_FN(scar_clean_turn8)
{
    CleanTrack k;
    float *o = at(c, c->r[5].w[0], 16), v[4];
    if (!o || !track_at(c, &k, 3) || !clean_read_turn8(v, &k, now(c), given(c, -30936), given(c, -32360))) { GUEST_FN(scar_clean_turn8)(c); return; }
    GIVE(8, "turn8", scar_clean_turn8, o, v, 4);
}
void GUEST_FN(scar_clean_place)(R5900Ctx *c);
HLE_FN(scar_clean_place)
{
    CleanTrack k;
    float *o = at(c, c->r[5].w[0], 12), v[3];
    if (!o || !track_at(c, &k, 12) || word(at(c, c->r[4].w[0], 28), 24) & 3) { GUEST_FN(scar_clean_place)(c); return; }
    clean_read_place(v, &k, now(c));
    GIVE(9, "place", scar_clean_place, o, v, 3);
}
void GUEST_FN(scar_clean_mix)(R5900Ctx *c);                           /* (out, from, to), how far in f12 */
HLE_FN(scar_clean_mix)
{
    float *o = at(c, c->r[4].w[0], 16), v[4];
    const float *a = at(c, c->r[5].w[0], 16), *b = at(c, c->r[6].w[0], 16);
    if (!(on & TRACKS) || !o || !a || !b || !clean_mix_turns(v, a, b, now(c), given(c, -32360))) { GUEST_FN(scar_clean_mix)(c); return; }
    GIVE(10, "mix", scar_clean_mix, o, v, 4);
}

/* ---- is this thing to be drawn? (scene, view, thing, place): its ball against the view, by the view's own function, then its box against what hides things: a table at
   0x830530, 160 bytes each: planes, +144 how many, +148 whose (+41 there: not now); how many there are at gp - 14332. The game's counts of these tests, which
   nothing but its own statistics reads, are not kept */
void GUEST_FN(scar_clean_thing)(R5900Ctx *c);
HLE_FN(scar_clean_thing)
{
    const uint32_t sp = c->r[29].w[0], view = c->r[5].w[0], thing_ = c->r[6].w[0];
    const uint32_t *walls = at(c, c->r[28].w[0] - 14332, 4), *thing = at(c, thing_, 4), *see = at(c, view, 4);
    const float *place = at(c, c->r[7].w[0], 64), *box = thing ? at(c, *thing, 56) : NULL;
    const uint32_t *way = see ? at(c, *see, 100) : NULL;
    float *ball = at(c, sp - 16, 16);
    if (!(on & WALLS) || !walls || *walls > 64 || !place || !box || !ball || !way) { GUEST_FN(scar_clean_thing)(c); return; }
    const uint32_t n = *walls;
#ifdef SCAR_CHECK_CLEAN
    const R5900Ctx keep = *c;
#endif
    float low[3], high[3];
    for (int k = 0; k < 3; k++) { ball[k] = box[10 + k] + place[12 + k]; low[k] = box[4 + k] + place[12 + k]; high[k] = box[7 + k] + place[12 + k]; }
    ball[3] = box[13];
    c->r[4].d[0] = (uint64_t)(int64_t)(int32_t)view;
    c->r[5].d[0] = (uint64_t)(int64_t)(int32_t)(sp - 16);
    c->r[29].w[0] = sp - 96;
    rc_dispatch(c, way[24]);
    c->r[29].w[0] = sp;
    int yes = (c->r[2].w[0] & 255) != 0;
    uint32_t k = 0;
    if (yes) for (; k < n && yes; k++) {
        const uint8_t *w = c->ram + 0x830530 + 160 * k;
        const int planes = (int)word(w, 144);
        if (planes < 0 || planes > 9 || c->ram[(word(w, 148) + 41) & (HLE_RAM_SIZE - 1)]) continue;
        yes = !clean_box_inside_convex(low, high, (const float (*)[4])(const void *)w, planes);
    }
#ifdef SCAR_CHECK_CLEAN
    *c = keep;
    SEEN(11, "thing", scar_clean_thing);
#else
    c->r[2].d[0] = yes;
    rounds(c, k, 0x4F4E70);
#endif
}

/* ---- the skin of a person for their shadow: 0x668920(me, pose). me: +56 faces (+12 how many, +16 the list), +60 points (+8) and normals (+12), +144 the rest of the
   skeleton (+12 bones, +28 matrices), +148 the skin: points of three bones (+12, how many +20) and of one (+8, +16). What comes after, the outline and the
   volume, stays with the game (0x668c00, 0x666320) */
static int skinned(R5900Ctx *c, uint32_t me_, uint32_t pose_)
{
    const uint8_t *me = at(c, me_, 152), *pose = at(c, pose_, 32), *mesh, *shape, *rest, *skin;
    if (!me || !pose || !(mesh = at(c, word(me, 56), 20)) || !(shape = at(c, word(me, 60), 16)) || !(rest = at(c, word(me, 144), 32)) || !(skin = at(c, word(me, 148), 24))) return 0;
    const uint32_t faces = word(mesh, 12), n3 = word(skin, 20), n1 = word(skin, 16), bones = pose[28] < word(rest, 12) ? pose[28] : word(rest, 12);
    if (!bones || bones > 64 || n3 > 20000 || n1 > 20000 || faces > 20000) return 0;
    float (*o)[4] = at(c, word(shape, 8), 16 * (n1 + n3)), (*normal)[4] = at(c, word(shape, 12), 16 * faces), m[64][16];
    const CleanSkin3 *p3 = n3 ? at(c, word(skin, 12), 32 * n3) : NULL;
    const CleanSkin1 *p1 = n1 ? at(c, word(skin, 8), 16 * n1) : NULL;
    const float *now_ = at(c, word(pose, 16), 64 * bones), *own = at(c, word(rest, 28), 64 * bones);
    const uint32_t list = word(mesh, 16) & (HLE_RAM_SIZE - 1);
    if (!o || !normal || (n3 && !p3) || (n1 && !p1) || !now_ || !own || list < 0x1000 || list & 1 || list > HLE_RAM_SIZE - 12 * faces) return 0;
    for (uint32_t k = 0; k < n3; k++) if (p3[k].bone[0] / 4 >= bones || p3[k].bone[1] / 4 >= bones || p3[k].bone[2] / 4 >= bones) return 0;
    for (uint32_t k = 0; k < n1; k++) if (p1[k].bone[0] / 4 >= bones) return 0;
    for (uint32_t k = 0; k < bones; k++) if (!clean_matrix_product(m[k], now_ + 16 * k, own + 16 * k)) return 0;
    if ((n3 && !clean_skin3(o, p3, (int)n3, (const float (*)[16])m)) || (n1 && !clean_skin1(o + n3, p1, (int)n1, (const float (*)[16])m))) return 0;
    clean_face_normals(normal, (const float (*)[4])o, (const int16_t (*)[6])(const void *)(c->ram + list), (int)faces);
    NOTED(o, 16 * (n3 + n1)); NOTED(normal, 16 * faces);
    rounds(c, bones + n3 + n1 + faces, 0x668B54);
    return 1;
}
static void call(R5900Ctx *c, uint32_t fn, uint32_t a, uint32_t b)
{
    c->r[4].d[0] = (uint64_t)(int64_t)(int32_t)a;
    c->r[5].d[0] = (uint64_t)(int64_t)(int32_t)b;
    rc_dispatch(c, fn);
}
int scar_clean_skin(R5900Ctx *c)                                      /* 0: left to the converted function */
{
    const uint32_t me = c->r[4].w[0], pose = c->r[5].w[0], sp = c->r[29].w[0];
    const uint32_t *it = pose ? at(c, pose, 4) : NULL, *way = it ? at(c, *it, 36) : NULL;
    if (!(on & SKIN) || !way) return 0;
    c->r[29].w[0] = sp - 192;
    call(c, way[8], pose, 0);                                         /* its matrices, if they are still to be made */
    const int done = skinned(c, me, pose);
    if (done) { n_skins++; call(c, 0x668C00, me, pose); call(c, 0x666320, me, pose); } else n_left++;
    c->r[29].w[0] = sp;
    c->r[4].d[0] = (uint64_t)(int64_t)(int32_t)me;
    c->r[5].d[0] = (uint64_t)(int64_t)(int32_t)pose;
    return done;
}

/* ---- the volume of the shadow of something that moves: 0x666980(thing). The game has worked out the outline: pairs of points at 0x833A20, their number at
   gp - 13504; triangles that look at the light at 0x834380, their number at gp - 13500. It goes to our own list of draws (scar_draw.c), not through a chain for a
   chip that is not there */
void GUEST_FN(scar_clean_volume)(R5900Ctx *c);
HLE_FN(scar_clean_volume)
{
    const uint32_t gp = c->r[28].w[0], sp = c->r[29].w[0], thing_ = c->r[4].w[0];
    const float *thing = at(c, thing_, 128);
    const uint8_t *shape = thing ? at(c, word(thing, 60), 12) : NULL, *owner = at(c, gw(gp - 13524), 16);
    if (!(on & VOLUME) || !scar_draw_on || scar_draw_skip != 1 || !shape || !owner || !gw(gp - 13504)) { GUEST_FN(scar_clean_volume)(c); return; }
    const uint32_t ctx = gw(0x835208), buffer = word(owner, 12);
    uint8_t *who = at(c, ctx, 1104);
    const uint8_t *stack = who ? at(c, word(who, 296), 16) : NULL;
    const uint8_t *top = stack ? at(c, word(stack, 12) + 64 * word(stack, 8), 64) : NULL;
    const uint32_t constants_ = who ? word(who, 928) : 0;
    uint8_t *constants = constants_ >> 28 == 7 ? (constants_ & 0x3FFF) <= 0x4000 - 0x1E0 ? hle_spr + (constants_ & 0x3FFF) : NULL : at(c, constants_, 0x1E0);
    if (!top || !constants || gw(gw(ctx) + 156) != 0x63B850) { GUEST_FN(scar_clean_volume)(c); return; }
    c->r[29].w[0] = sp - 208;
    c->r[6].d[0] = (uint64_t)(int64_t)(int32_t)gw(0x7CE958);
    call(c, gw(gw(buffer) + 40), buffer, 0x46464944);
    c->r[29].w[0] = sp;
    c->r[4].d[0] = (uint64_t)(int64_t)(int32_t)thing_;
    const uint32_t edges = gw(gp - 13504), faces = gw(gp - 13500);
    const float far_ = thing[31], away[3] = {thing[23] * far_, thing[24] * far_, thing[25] * far_};
    const float *points = at(c, word(shape, 8), 16);
    memcpy(constants + 64, top, 64); NOTED(constants + 64, 64);       /* what the draws after it find there */
    who[1081] = 1; NOTED(who + 1081, 1);
    if (!points || !scar_draw_volume(ctx, (const float (*)[4])points, away, (const int16_t (*)[2])(const void *)(c->ram + 0x833A20), edges, (const int16_t (*)[3])(const void *)(c->ram + 0x834380), faces)) {
        n_left++;
        GUEST_FN(scar_clean_volume)(c);
        return;
    }
    n_volumes++;
    rounds(c, edges + 2 * faces, 0x666B54);
}

/* ---- which kind an object is (the dynamic_cast of the game's compiler): (object, where its table is, the kind wanted, _, throw?). The answer depends only on the
   kind of the object, where in it this part lies, and the kind wanted: the converted function finds it once, and it is remembered with the rounds it took */
void GUEST_FN(scar_clean_kind)(R5900Ctx *c);
HLE_FN(scar_clean_kind)
{
    static struct { uint32_t of, lies, wanted, turns; int32_t moves; int state; } known[3][1024];      /* state 1: moved by moves, 2: is not one */
    const uint32_t object = c->r[4].w[0], wanted = c->r[6].w[0], *table = object ? at(c, object + c->r[5].w[0], 4) : NULL, *about = table ? at(c, *table, 8) : NULL;
    if (!(on & KINDS) || !about || c->r[8].d[0]) { GUEST_FN(scar_clean_kind)(c); return; }
    const uint32_t of = about[0], lies = about[1], k = ((of >> 2) * 31 + (wanted >> 2) + lies * 7) % 1024;
    __typeof__(&known[0][0]) it = &known[SIDE][k];
    if (!it->state || it->of != of || it->lies != lies || it->wanted != wanted) {
        const uint32_t before = (uint32_t)TURNS;
        GUEST_FN(scar_clean_kind)(c);
        const uint32_t v = c->r[2].w[0], turns = (uint32_t)TURNS - before;
        it->of = of; it->lies = lies; it->wanted = wanted;
        it->turns = turns < 100000 ? turns : 0;
        it->moves = (int32_t)(v - object); it->state = v ? 1 : 2;
        return;
    }
    const uint32_t v = it->state == 1 ? object + (uint32_t)it->moves : 0, turns = it->turns;
#ifdef SCAR_CHECK_CLEAN
    GUEST_FN(scar_clean_kind)(c);
    const float mine = c->r[2].w[0] == v, its = 1;
    differ(12, "kind", &mine, &its, 1);
#else
    c->r[2].d[0] = (uint64_t)(int64_t)(int32_t)v;
    rounds(c, turns, 0x6E9048);
#endif
    (void)turns;
}

/* ---- which things a box touches: 0x724420(world, search, lists). world: +160 and +164 the list of what stays, +176 and +180 of what moves, +192 the half of the widest
   of the first. A thing: +8 its box, +52 bits (4: always; 7 on: its parts). search: +40 how many it still wants and +44 found, +56 its box. What is touched goes to
   the game's own 0x727180, which may change the lists */
typedef struct { R5900Ctx *c; const uint8_t *world; uint8_t *search; uint32_t search_, lists, sp, n; CleanWorld w; } Touch;
static int lists_of(Touch *t)
{
    CleanList *const l[2] = {&t->w.still, &t->w.moving};
    static const uint8_t where[2] = {160, 176}, bit[2] = {2, 1};
    for (int k = 0; k < 2; k++) {
        const uint32_t from = word(t->world, where[k]), to = word(t->world, where[k] + 4u);
        l[k]->count = 0;
        if (!(t->lists & bit[k]) || to <= from) continue;
        if (!(l[k]->items = at(t->c, from, to - from))) return 0;
        l[k]->count = (int)((to - from) / 4);
    }
    t->w.widest = real(t->world, 192);
    return 1;
}
static int touched(void *user, int list, uint32_t item)
{
    Touch *const t = user;
    R5900Ctx *const c = t->c;
    (void)list;
    t->n++;
    if (word(c->ram + (item & (HLE_RAM_SIZE - 1)), 52) >> 7) {
        c->r[29].w[0] = t->sp;
        call(c, 0x727180, t->search_, item);
        if (!lists_of(t)) return 1;
    }
    return !word(t->search, 40) && t->search[44];
}
void GUEST_FN(scar_clean_touch)(R5900Ctx *c);
HLE_FN(scar_clean_touch)
{
    const uint32_t sp = c->r[29].w[0];
    Touch t = {.c = c, .world = at(c, c->r[4].w[0], 196), .search = at(c, c->r[5].w[0], 80), .search_ = c->r[5].w[0], .lists = c->r[6].w[0], .sp = sp - 96,
               .w = {.base = c->ram, .mask = HLE_RAM_SIZE - 1, .box_at = 8, .flag_at = 52, .flag_bit = 4}};
    if (!(on & TOUCH) || !t.world || !t.search || !lists_of(&t)) { GUEST_FN(scar_clean_touch)(c); return; }
    float low[3], high[3];
    memcpy(low, t.search + 56, 12); memcpy(high, t.search + 68, 12);
    clean_box_query(&t.w, low, high, touched, &t);
    c->r[29].w[0] = sp;
    n_touch++;
    rounds(c, t.n, 0x724774);
}

/* ---- a character's move for a situation: 0x586730(table, situation, level, kind, least, name). The same questions come in every frame. The converted function's answer is
   remembered for half a second, for as long as the table and the bits it goes by (+68) are what they were. Questions with a name are always the game's */
void GUEST_FN(scar_clean_move)(R5900Ctx *c);
HLE_FN(scar_clean_move)
{
    typedef struct { uint32_t ask[5], me[18], bits, turns; uint64_t from, answer; int full; } Move;
    static Move known[3][256];
    const uint32_t me_ = c->r[4].w[0], what = c->r[5].w[0], ask[5] = {me_, what, c->r[6].w[0], c->r[7].w[0], c->r[8].w[0]};
    const uint32_t *const me = at(c, me_, 72);
    const uint32_t *const bits = me && what < 256 ? at(c, me[17] + 4 * (what >> 5) + 4, 4) : NULL;
    if (!(on & MOVES) || !bits || what == 1) { GUEST_FN(scar_clean_move)(c); return; }
    Move *const it = &known[SIDE][((me_ >> 4) * 31 + what * 17 + ask[2] * 5 + ask[3] * 3 + ask[4]) % 256];
    if (it->full && hle_frame - it->from < 30 && !memcmp(it->ask, ask, sizeof ask) && it->bits == *bits && !memcmp(it->me, me, sizeof it->me)) {
#ifdef SCAR_CHECK_CLEAN
        GUEST_FN(scar_clean_move)(c);
        const float mine = c->r[2].d[0] == it->answer, its = 1;
        differ(13, "move", &mine, &its, 1);
#else
        c->r[2].d[0] = it->answer;
        rounds(c, it->turns, 0x5867B0);
#endif
        return;
    }
    const uint32_t before = (uint32_t)TURNS;
    GUEST_FN(scar_clean_move)(c);
    const uint32_t turns = (uint32_t)TURNS - before;
    *it = (Move){.bits = *bits, .turns = turns < 100000 ? turns : 0, .from = hle_frame, .answer = c->r[2].d[0], .full = 1};
    memcpy(it->ask, ask, sizeof ask); memcpy(it->me, me, sizeof it->me);
}

/* ---- is a ball (centre; the radius in f12) hidden by one of the walls above? 0x60a650: 2: by one; 1: by none, and it is clear of them all; 0: one of them cuts it. A wall whose own
   box (+44, if +40) has the centre inside does not count */
void GUEST_FN(scar_clean_hidden)(R5900Ctx *c);
HLE_FN(scar_clean_hidden)
{
    const float *p = at(c, c->r[4].w[0], 12), r = now(c);
    const uint32_t *walls = at(c, c->r[28].w[0] - 14340, 12);         /* in use?, .., how many */
    if (!(on & WALLS) || !p || !walls || walls[0] != 1 || walls[2] > 64) { GUEST_FN(scar_clean_hidden)(c); return; }
    int yes = 1;
    uint32_t k = 0;
    for (; k < walls[2] && yes != 2; k++) {
        const uint8_t *w = c->ram + 0x830530 + 160 * k, *own = at(c, word(w, 148), 104);
        const int planes = (int)word(w, 144);
        if (!own || planes < 0 || planes > 9) { GUEST_FN(scar_clean_hidden)(c); return; }
        if (own[40] && clean_point_in_box((const CleanTurnedBox *)(const void *)(own + 44), p)) continue;
        const int how = clean_sphere_inside_convex(p, r, (const float (*)[4])(const void *)w, planes);
        if (how == 2) yes = 2; else if (how == 1) yes = 0;
    }
    SEEN(14, "hidden", scar_clean_hidden);
    rounds(c, k, 0x60A724);
}

/* ---- the loader's reads: 0x61bba0(stream, to, size, how many, kind of memory). The stream: +12 to +16 its state, +24, +48 and +64 what was taken, +44 the buffer, +52 how much is
   in it. When it is not all there, and every 1024 bytes, when the loader looks at the clock (unless +13), the converted function does it */
void GUEST_FN(scar_clean_take)(R5900Ctx *c);
HLE_FN(scar_clean_take)
{
    uint8_t *me = at(c, c->r[4].w[0], 68);
    const uint32_t to = c->r[5].w[0], size = c->r[6].w[0], many = c->r[7].w[0];
    if ((on & TAKES) && me && size <= 1024 && many <= 1024 && c->r[8].d[0] == 1 && !me[16] && me[12] && me[14] && !me[15] && to >> 28 != 7) {
        const uint32_t n = size * many, taken = word(me, 64) + n, filled = word(me, 52), o = to & (HLE_RAM_SIZE - 1);
        uint32_t next = word(me, 48);
        const uint8_t *buffer = filled <= 1u << 20 ? at(c, word(me, 44), filled) : NULL;
        const uint32_t from = word(me, 44) & (HLE_RAM_SIZE - 1);
        if ((me[13] || taken < 1024) && buffer && o >= 0x1000 && o < HLE_RAM_SIZE - n && (o + n <= from || o >= from + filled) && clean_take(c->ram + o, buffer, &next, filled, n)) {
            const uint32_t all = word(me, 24) + n;
            memcpy(me + 24, &all, 4); memcpy(me + 48, &next, 4); memcpy(me + 64, &taken, 4);
            NOTED(c->ram + o, n); NOTED(me + 24, 44);
            c->r[2].d[0] = 1;
            rounds(c, n / 16 + 1, 0x61BEF4);
            return;
        }
    }
    GUEST_FN(scar_clean_take)(c);
}
