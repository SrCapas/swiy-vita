/* scar_p3d.c - see scar_p3d.h. Written against the interfaces of PS2RC (SandstoneDev). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "scar_draw.h"
#include "scar_clean.h"
#include "scar_hold.h"
#include "scar_p3d.h"

static uint64_t from;
static int scar_p3d_shadows = 1;                             /* --native-shadows 0: people, cars and things cast none */
static FILE *out;
static uint32_t n_rec;
#ifdef SCAR_BESIDE
#define HAND (hle_side() == 2)                                /* --beside-halves: two threads draw */
#else
#define HAND 0
#endif
static int in_loose_of[2];                                    /* the piece being sent holds loose vertices */
#define in_loose in_loose_of[HAND]

int scar_p3d_option(const char *name, const char *v)
{
    if (!strcmp(name, "--native-shadows")) { scar_p3d_shadows = atoi(v); return 1; }
    if (strcmp(name, "--p3d-dump")) return 0;
    from = strtoull(v, NULL, 10);
    return 1;
}

void scar_p3d_frame(void)
{
    scar_hold_frame();
    if (out) {
        int bad = ferror(out);
        bad |= fclose(out) != 0;
        out = NULL;
        from = 0;
        FILE *ram = fopen("p3d_ram.bin", "wb");               /* the materials and textures, to follow offline */
        bad |= !ram || fwrite(hle_ram, 1, HLE_RAM_SIZE, ram) != HLE_RAM_SIZE;
        if (ram) bad |= fclose(ram) != 0;
        LOG("P3D: %u draws recorded, p3d.bin and p3d_ram.bin %s\n", (unsigned)n_rec, bad ? "NOT WRITTEN" : "written");
    } else if (from && hle_frame >= from) {
        out = fopen("p3d.bin", "wb");
        from = 0;
        if (!out) { LOG("P3D: cannot write p3d.bin\n"); return; }
        LOG("P3D: recording the frame that starts at blank %llu\n", (unsigned long long)hle_frame);
    }
}

/* one record of kinds 0 to 5: 8 words (kind, a1, a2, a3, ra, block address, block size, blank), then the pieces below, zeros where a pointer is null */
#define N_CTX 1104                                            /* the context */
#define N_CONST 512                                           /* what it sends to VU1 ahead of a draw */
#define N_GS 512                                              /* the GS registers the materials keep in the scratchpad (3900..) */
#define N_SHADER 160
#define N_BUFFER 64

static void put(uint32_t a, uint32_t n)
{
    static const uint8_t none[N_CTX];
    const int spr = a >> 28 == 7;                             /* the constants are built in the scratchpad */
    a &= HLE_RAM_SIZE - 1;
    if (spr ? a > 0x4000 - n : a < 0x4000 || a > HLE_RAM_SIZE - n) fwrite(none, 1, n, out);
    else fwrite(hle_ram + a, 1, n, out);
}

static void record(uint32_t kind, uint32_t ctx, const uint32_t *arg, uint32_t ra)
{
    uint32_t shader = kind == 0 && !arg[0] ? gw(ctx + 1044) : arg[0], buffer = arg[1];
    uint32_t block = gw(buffer + 24) & (HLE_RAM_SIZE - 1), size = gw(buffer + 28);
    if (block < 0x4000 || size > HLE_RAM_SIZE - block) size = 0;
    uint32_t h[8] = {kind, shader, buffer, arg[2], ra, block, size, (uint32_t)hle_frame};
    fwrite(h, sizeof h, 1, out);
    put(ctx, N_CTX);
    put(gw(ctx + 928), N_CONST);
    fwrite(hle_spr + 0x3900, 1, N_GS, out);
    put(shader, N_SHADER);
    put(buffer, N_BUFFER);
    fwrite(hle_ram + block, 1, size, out);
    n_rec++;
}

/* after the guest's own code: the constants and the registers are then the ones this draw used */
#define DRAW(name, kind) \
    void GUEST_FN(name)(R5900Ctx *c); \
    HLE_FN(name) \
    { \
        if (!out && !scar_draw_on) { GUEST_FN(name)(c); return; } \
        const uint32_t ctx = ARG(0), arg[3] = {ARG(1), ARG(2), ARG(3)}, ra = (uint32_t)c->r[31].d[0]; \
        GUEST_FN(name)(c); \
        scar_draw_mesh(kind, ctx, arg[0], arg[1]); \
        if (out) record(kind, ctx, arg, ra); \
    }
DRAW(scar_p3d_draw, 0)
/* a shadow drawn again and, once its shader's state is known, the scenery's only build parts of the chain that nobody will read (scar_p3d_matrix has to run:
   it opens the buffer the volumes go to) */
#define BUILD(name, kind) \
    void GUEST_FN(name)(R5900Ctx *c); \
    HLE_FN(name) \
    { \
        if (!out && !scar_draw_on) { GUEST_FN(name)(c); return; } \
        const uint32_t ctx = ARG(0), arg[3] = {ARG(1), ARG(2), ARG(3)}, ra = (uint32_t)c->r[31].d[0]; \
        if (kind == 1 && !scar_p3d_shadows && !out) return; \
        const int idle = !out && scar_draw_on && scar_draw_skip && (kind == 1 || scar_draw_known(kind, ctx, arg[0])); \
        if (!idle) GUEST_FN(name)(c); \
        scar_draw_mesh(kind, ctx, arg[0], arg[1]); \
        if (out) record(kind, ctx, arg, ra); \
    }
/* the volumes of the shadows of people (0x668920) and things (0x666f30): silhouettes worked out on the CPU. The PS2 counts them in a 16-bit buffer, here
   the GPU's stencil does (scar_draw_shadows) */
#define VOLUME(name) \
    void GUEST_FN(name)(R5900Ctx *c); \
    HLE_FN(name) { if (out || !scar_draw_on || scar_draw_skip != 1 || scar_p3d_shadows) GUEST_FN(name)(c); }
VOLUME(scar_p3d_volume)
void GUEST_FN(scar_p3d_volume2)(R5900Ctx *c);
HLE_FN(scar_p3d_volume2)
{
    if (!out && scar_draw_on && scar_draw_skip == 1 && !scar_p3d_shadows) return;
    if (!scar_clean_skin(c)) GUEST_FN(scar_p3d_volume2)(c);
}
BUILD(scar_p3d_again, 1)
DRAW(scar_p3d_matrix, 2)
BUILD(scar_p3d_scene, 3)
BUILD(scar_p3d_scene2, 4)
BUILD(scar_p3d_scene3, 5)

/* cars, boats and helicopters: one call draws their n parts (context, shader, parts, matrices, damage, .., n), each with a matrix of its own. The
   game's code makes the constants of a part (0x6363d0) right before it sends it: that is where the part is taken; missing parts are passed over */
static struct { uint32_t ctx, shader, part, n, k; } vehicle_of[2];
#define vehicle vehicle_of[HAND]
void GUEST_FN(scar_p3d_constants)(R5900Ctx *c);
HLE_FN(scar_p3d_constants)
{
    GUEST_FN(scar_p3d_constants)(c);
    if (!vehicle.n) return;
    while (vehicle.k < vehicle.n && !gw(vehicle.part + 4 * vehicle.k)) vehicle.k++;
    if (vehicle.k < vehicle.n) scar_draw_mesh(0, vehicle.ctx, vehicle.shader, gw(vehicle.part + 4 * vehicle.k++));
}
void GUEST_FN(scar_p3d_vehicle)(R5900Ctx *c);
HLE_FN(scar_p3d_vehicle)
{
    if (scar_draw_on) {
        vehicle.ctx = ARG(0); vehicle.shader = ARG(1); vehicle.part = ARG(2); vehicle.k = 0;
        vehicle.n = c->r[10].w[0] <= 64 ? c->r[10].w[0] : 0;
    }
    GUEST_FN(scar_p3d_vehicle)(c);
    vehicle.n = 0;
}
/* the sea: the game works out what its VU1 program needs, and sends it */
void GUEST_FN(scar_p3d_sea)(R5900Ctx *c);
HLE_FN(scar_p3d_sea)
{
    const uint32_t renderer = ARG(0);
    GUEST_FN(scar_p3d_sea)(c);
    scar_draw_sea(renderer);
}

/* the blind rage's look, laid over the picture before the counters are. The game's own code runs only where the PS2's chips are to draw */
void GUEST_FN(scar_p3d_rage)(R5900Ctx *c);
HLE_FN(scar_p3d_rage)
{
    const uint32_t renderer = ARG(0);
    if (out || !scar_draw_on || !scar_draw_skip) GUEST_FN(scar_p3d_rage)(c);
    scar_draw_rage(renderer);
}

/* effects over the whole picture that keep nothing: film grain and glow. Not drawn natively, so not built either */
#define EFFECT(name) \
    void GUEST_FN(name)(R5900Ctx *c); \
    HLE_FN(name) { if (out || !scar_draw_on || !scar_draw_skip) GUEST_FN(name)(c); }
EFFECT(scar_p3d_effect1)
EFFECT(scar_p3d_effect2)

/* kinds 6 (a piece of the chain) and 7 (data a tag of it refers to): the 8 words, then the bytes; word 2 tells who sent it (nm) */
static uint32_t host_ra;                                      /* where the host code called from: the translated code keeps no guest ra */

static void raw(uint32_t kind, uint32_t ra, uint32_t a, uint32_t n, uint32_t tag)
{
    const int spr = a >> 28 >= 7;                             /* the scratchpad: 0x7000xxxx, or bit 31 in a tag */
    a &= HLE_RAM_SIZE - 1;
    if (n > (spr ? 0x4000u : (uint32_t)HLE_RAM_SIZE) || a > (spr ? 0x4000u : (uint32_t)HLE_RAM_SIZE) - n) n = 0;
    uint32_t h[8] = {kind, tag, host_ra, 0, ra, a, n, (uint32_t)hle_frame};
    fwrite(h, sizeof h, 1, out);
    fwrite((spr ? hle_spr : hle_ram) + a, 1, n, out);
}

static void chain(uint32_t ra, uint32_t a, uint32_t end, int depth)
{
    for (int k = 0; k < 4096 && (!end || a < end); k++) {
        const uint32_t t = gw(a), to = gw(a + 4), n = (t & 0xFFFF) * 16, id = t >> 28 & 7;
        if (depth) raw(6, ra, a, 16 + (id == 0 || id == 3 || id == 4 ? 0 : n), t);
        if (id == 0 || id == 3 || id == 4) { raw(7, ra, to, n, t); a += 16; if (!id) return; continue; }
        if (id == 5 && depth < 4) chain(ra, to, 0, depth + 1);
        if (id >= 6) return;
        a = id == 2 ? to : a + 16 + n;
        if (id == 2 && !depth) return;
    }
}

void GUEST_FN(scar_p3d_send)(R5900Ctx *c);
HLE_FN(scar_p3d_send)                                         /* (list, address, quadwords) */
{
    if (scar_draw_on) {
        const uint32_t at = ARG(1), n = ARG(2) * 16, lim = at >> 28 == 7 ? 0x4000 - (at & 0x3FFF) : 0;
        if (n <= lim) {                                      /* the pieces are built in the scratchpad */
            const int keep = scar_draw_skip;
            if (out) scar_draw_skip = 0;                     /* a recording wants all of it */
            const uint32_t left = scar_draw_send(hle_spr + (at & 0x3FFF), n, in_loose);
            scar_draw_skip = keep;
            /* With nothing left to send, the converted function only waits for chips that have nothing to do, and turns to the other half of the scratchpad: what it
               left behind each of the last times is put there again. Every 256th time it does it itself */
            c->r[6].d[0] = left / 16;
            const uint32_t list = ARG(0);
            if (!left && !out && list >> 28 != 7 && !(list & 3)) {
                static struct { uint32_t list, was, now[2], times; } known[3][4];
                uint32_t *const half = (uint32_t *)(void *)(hle_ram + ((list + 12) & (HLE_RAM_SIZE - 1)));
#ifdef SCAR_BESIDE
                __typeof__(&known[0][0]) it = &known[hle_side()][((list >> 4) & 1) * 2 + (*half & 1)];
#else
                __typeof__(&known[0][0]) it = &known[0][((list >> 4) & 1) * 2 + (*half & 1)];
#endif
                if (it->list == list && it->was == *half && ++it->times & 255) {
                    memcpy(half, it->now, 8); HLE_NOTE(half, 8);
                    return;
                }
                it->was = *half;
                GUEST_FN(scar_p3d_send)(c);
                it->list = list; memcpy(it->now, half, 8);
                return;
            }
        }
    }
    if (out) {
        const uint32_t ra = (uint32_t)c->r[31].d[0], n = ARG(2) * 16;
        host_ra = (uint32_t)(uintptr_t)__builtin_return_address(0);
        raw(6, ra, ARG(1), n, gw(ARG(1)));
        chain(ra, ARG(1), ARG(1) + n, 0);
    }
    GUEST_FN(scar_p3d_send)(c);
}

/* the copies of an object: a1 VU1 address, a2 list of n little programs that each load one matrix */
void GUEST_FN(scar_p3d_copies)(R5900Ctx *c);
HLE_FN(scar_p3d_copies)
{
    if (scar_draw_on) {
        const uint8_t *p[64];
        const uint32_t list = ARG(2), n = ARG(3), size = (uint32_t)c->r[8].d[0];
        uint32_t k = 0;
        for (; k < n && k < 64 && size == 144; k++) {
            const uint32_t a = gw(list + 4 * k) & (HLE_RAM_SIZE - 1);
            if (a < 0x4000 || a > HLE_RAM_SIZE - 144) break;
            p[k] = hle_ram + a;
        }
        scar_draw_copies(p, k);
        if (scar_draw_skip && !out) return;
    }
    GUEST_FN(scar_p3d_copies)(c);
}

/* loose primitives: BeginPrims(shader, kind, form, count), then every full or last buffer of vertices goes out */
void GUEST_FN(scar_p3d_begin)(R5900Ctx *c);
HLE_FN(scar_p3d_begin)
{
    const uint32_t ctx = ARG(0), shader = ARG(1), kind = ARG(2);
    GUEST_FN(scar_p3d_begin)(c);
    scar_draw_begin(ctx, shader, kind);
}
void GUEST_FN(scar_p3d_vertices)(R5900Ctx *c);
HLE_FN(scar_p3d_vertices)
{
    in_loose = 1;
    GUEST_FN(scar_p3d_vertices)(c);
    in_loose = 0;
}
void GUEST_FN(scar_p3d_vertices2)(R5900Ctx *c);
HLE_FN(scar_p3d_vertices2)
{
    in_loose = 1;
    GUEST_FN(scar_p3d_vertices2)(c);
    in_loose = 0;
}
