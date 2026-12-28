/* scar_draw.c - see scar_draw.h. Written against the interfaces of PS2RC (SandstoneDev). */
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#define SCAR_DRAW_FILE
#include "scar_draw.h"
#include "clean_math.h"
#include "scar_near.h"
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif
#include "scar_gs.h"
#include "scar_pool.h"

/* --beside-halves (scar_beside.c): two threads take the draws of a picture, each its half. This file is compiled twice then (scar_draw_b.c): each hand has its own
   list and its own idea of the GS's registers. BOTH: what the two have in common; the meshes and textures are looked up and made by one at a time (LOCK) */
#ifndef SCAR_BESIDE
#define BOTH(declared, name) static declared
#elif defined SCAR_DRAW_B
#define BOTH(declared, name) extern declared __asm__("scar_draw_both_" #name)
#else
#define BOTH(declared, name) declared __asm__("scar_draw_both_" #name)
#endif
#ifdef SCAR_DRAW_B
#define IS(value)
#else
#define IS(value) = value
int scar_draw_on, scar_draw_skip = 1, scar_draw_sharp = 8;
#endif
#ifdef SCAR_BESIDE
void scar_beside_rest(void);
BOTH(char held, held);
#define LOCK do { while (__atomic_test_and_set(&held, __ATOMIC_ACQUIRE)) scar_beside_rest(); } while (0)
#define UNLOCK __atomic_clear(&held, __ATOMIC_RELEASE)
#else
#define LOCK ((void)0)
#define UNLOCK ((void)0)
#endif
BOTH(float scar_draw_soft, soft) IS(20);      /* --native-soft N: leaves and grass nearer than so many metres have their soft edges as on the PS2, in a second draw; 0: none */
BOTH(int scar_draw_seas, seas) IS(1);         /* --native-sea 0: no sea */
BOTH(int scar_draw_even, even) IS(1);         /* --native-even 0: the water around the city with its colours by the distance */
BOTH(int scar_draw_rages, rages) IS(1);        /* --native-rage 0: the blind rage does not change the picture */
BOTH(int scar_draw_hud, hud) IS(1);
BOTH(int scar_draw_marks, marks) IS(1);        /* --native-marks 0: the textures' marks still go to the chips' models */
static uint64_t dump_from;
static char dump_path[96] = "room_c.bin", shot[80];

#define RAM(a) ((a) & (HLE_RAM_SIZE - 1))
#define MESHES 8192                    /* powers of two */
#define MESH_AT(addr) (((addr) >> 4) * 0x9E3779B1u >> 19 & (MESHES - 1))
#define TEXTURES 2048
#define ITEMS 4096
#define LIGHTS 1024
#define COPIES 64
#define SKINS 96
#define MAX_V 60000
#define CLIPS 1024

BOTH(ScarMesh mesh[MESHES], mesh);
BOTH(ScarTexture tex[TEXTURES], tex);
BOTH(uint32_t meshes, meshes);
BOTH(uint32_t textures, textures);
/* a frame's list. Two: the back end may still be reading the last one, on another core, while the next is made */
#define LIST \
    ScarItem item[ITEMS]; \
    ScarMesh passing[2048]; \
    ScarItem sky[SCAR_SKY_ITEMS]; \
    ScarSea sea; \
    ScarRage rage; \
    float light[LIGHTS][8][4], bones[SKINS][SCAR_BONES * 3][4], clip[CLIPS][4][4];
struct Lists { LIST };
#define TURN sizeof(float[SCAR_BONES * 3][4])                     /* (a light's 128 bytes go into it) */
struct List {                          /* passing: meshes the game is still writing, made for one frame. Whole turns of a skin's bones: one list's lights and bones can be told as another's, */
    LIST                               /* with a number beyond its own (TOLD): the second hand's list goes behind the first's without a copy of them */
    char even[TURN - sizeof(struct Lists) % TURN];
};
_Static_assert(sizeof(struct List) % TURN == 0 && TURN % sizeof(float[8][4]) == 0, "lists told as one another's");
#define TOLD(array, to) ((int)((const char *)now->array - (const char *)(to)) / (int)sizeof now->array[0])
#ifdef SCAR_BESIDE
BOTH(struct List all_lists[4], all_lists);
#ifdef SCAR_DRAW_B
#define lists (all_lists + 2)
#else
#define lists all_lists
#endif
static struct List *now = lists;
#else
static struct List lists[2], *now = lists;
#endif
/* the second hand's draws stay where it made them: they come after the first `front` */
static uint32_t front = ~0u;
static ScarItem *behind;
static inline ScarItem *item_nth(uint32_t k) { return k < front ? &now->item[k] : &behind[k - front]; }
static uint32_t earlier;               /* 1: the second half of a picture: there are draws before the first of this list */
static uint32_t items, lights, copies, passings, clips, skies;
static int sea_seen, rage_seen;
static uint8_t clip_from[80];             /* what the last of now->clip was made from */
static float copy[COPIES][4][4];
static uint32_t skins;
static float vu_bones[128][4];         /* VU1's memory from 0x380 on, as the chain writes it */
BOTH(uint32_t frame_no, frame_no);
BOTH(int full, full);                       /* no more places in the tables: everything starts again after this frame */
BOTH(int no_room, no_room);                    /* the back end's memory did not do for something of this frame */
static int no_texture;                 /* .. for the texture just asked for: its draw is left out, it would be white */
static void mesh_drop(ScarMesh *m)
{
    if (m->room[0]) scar_be_free(0, m->sv ? (void *)m->sv : (void *)m->v, m->room[0]);
    if (m->room[1]) scar_be_free(0, m->i, m->room[1]);
    m->room[0] = m->room[1] = 0;
    m->v = NULL; m->sv = NULL; m->i = NULL;
}
static void texture_drop(ScarTexture *t)
{
    if (t->room) scar_be_free(1, t->px, t->room);
    if (t->pal) scar_be_free(1, t->pal, 1024);
    t->room = 0;
    t->px = NULL; t->pal = NULL;
}

static struct {
    uint64_t wrong, known, sends, unsent, frames, items, lost, skinned, blood, volumes, even, made, made_again, made_tex, seas, rages, soft, put_back, left, resets, dropped, forgotten, tight, shine, cars, layers, odd_blend, odd_test, odd_mesh, odd_tex, odd_lens, odd_loose, odd_board, loose, wipes;
} st;

BOTH(int scar_draw_quick, quick) IS(1);         /* --native-quick 0: smoke, sparks and letters one number at a time, as before (the Vita: four, with NEON; a place may come out 1 in 32000 off) */
int scar_draw_option(const char *name, const char *v)
{
    if (!strcmp(name, "--native")) { scar_draw_on = atoi(v) != 0; return 1; }
    if (!strcmp(name, "--native-thread")) { scar_be_thread = atoi(v); return 1; }
    if (!strcmp(name, "--gpu-cuts")) { scar_be_cuts = atoi(v); return 1; }
    if (!strcmp(name, "--gpu-half")) { scar_be_half = atoi(v); return 1; }
    if (!strcmp(name, "--gpu-parts")) { scar_be_parts = atoi(v); return 1; }
    if (!strcmp(name, "--native-hud")) { scar_draw_hud = atoi(v); return 1; }
    if (!strcmp(name, "--native-quick")) { scar_draw_quick = atoi(v); return 1; }
    if (!strcmp(name, "--native-sea")) { scar_draw_seas = atoi(v); return 1; }
    if (!strcmp(name, "--native-rage")) { scar_draw_rages = atoi(v); return 1; }
    if (!strcmp(name, "--native-marks")) { scar_draw_marks = atoi(v); return 1; }
    if (!strcmp(name, "--native-sharp")) { const int n = atoi(v); scar_draw_sharp = n < 0 ? 0 : n > 31 ? 31 : n; return 1; }
    if (!strcmp(name, "--native-soft")) { scar_draw_soft = (float)atof(v); return 1; }
    if (!strcmp(name, "--native-even")) { scar_draw_even = atoi(v); return 1; }
    if (!strcmp(name, "--native-skip")) { scar_draw_skip = atoi(v); return 1; }
    if (!strcmp(name, "--native-dump")) { dump_from = strtoull(v, NULL, 10); scar_draw_on = 1; return 1; }
    return 0;
}

static void mul(float o[4][4], const float a[4][4], const float b[4][4])
{
#ifdef __ARM_NEON
    const float32x4_t b0 = vld1q_f32(b[0]), b1 = vld1q_f32(b[1]), b2 = vld1q_f32(b[2]), b3 = vld1q_f32(b[3]);
    for (int i = 0; i < 4; i++) {
        const float32x4_t q = vld1q_f32(a[i]);
        vst1q_f32(o[i], vmlaq_lane_f32(vmlaq_lane_f32(vmlaq_lane_f32(vmulq_lane_f32(b0, vget_low_f32(q), 0), b1, vget_low_f32(q), 1), b2, vget_high_f32(q), 0), b3, vget_high_f32(q), 1));
    }
    return;
#endif
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) o[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j] + a[i][3] * b[3][j];
}

/* one frame in 64 is timed: what this file costs the game's thread, the drawing itself apart */
BOTH(int timing, timing);
static double spent, spent_at;
static unsigned spent_n;
double hle_host_seconds(void);
#define TIME_IN if (timing) spent_at = hle_host_seconds()
#define TIME_OUT if (timing) spent += hle_host_seconds() - spent_at

/* a sum of n numbers, in four that do not wait for one another: a product takes the processor several cycles, and one chain of them is all waiting.
   Only compared with sums made here */
static inline uint32_t sum_words(uint32_t h, const void *from, uint32_t n)
{
    enum { BY = 0x01000193 };
    const uint8_t *p = from;
    uint32_t a = h, b = h ^ 0x9E3779B1u, c = h ^ 0x85EBCA6Bu, d = h ^ 0xC2B2AE35u, v, w, x, y;
    for (; n >= 4; n -= 4, p += 16) {                                 /* (one by one: an array of them would go through the stack) */
        memcpy(&v, p, 4); memcpy(&w, p + 4, 4); memcpy(&x, p + 8, 4); memcpy(&y, p + 12, 4);
        a = (a ^ v) * BY; b = (b ^ w) * BY; c = (c ^ x) * BY; d = (d ^ y) * BY;
    }
    for (; n; n--, p += 4) { memcpy(&v, p, 4); a = (a ^ v) * BY; }
    a = (a ^ b >> 15 ^ b) * BY; a = (a ^ c >> 15 ^ c) * BY; a = (a ^ d >> 15 ^ d) * BY;
    return a ^ a >> 15;
}
static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

/* ------------------------------------------------------------------ state */
static uint64_t r_alpha = 0x2A, r_test, r_zbuf, r_frame, r_scissor;
static uint8_t r_clamp;                /* CLAMP: 1 the texture does not repeat sideways, 2 nor up and down: the frames of messages and menus, whose edges would mix with the far side */
static uint8_t r_full;                 /* FBA: whatever is drawn leaves an alpha of 128 or more in the picture. 2: and then a second pass, that turns FBA off again, puts there how
                                          much of the light is light 0's, wherever the first painted, however thin its texture is there */
static int wiped;                      /* the game cleared the depth since the last draw that looks at it */
static void shine_starts(void);
static uint32_t texa;                  /* the alpha that textures without one of their own get */
static float room_shade;               /* the sheet of shadows that comes next takes this share of the light, whatever the picture's alpha says; 0: it goes by the alpha */
static int shine_next, shine_on;       /* shine_on: this frame's picture has it in its alpha already */
static uint8_t shine = 0x14;
static float ground = 0.25f;          /* the alpha streets leave in the picture (light 0 on level ground), of the last shine seen: shadows on them count that much */
static int hud_on;
static uint64_t wiped_in;              /* .. and it was done here inside this scissor already */
static float r_clear = 1;              /* its alpha, for the program at 0x560 */
static float r_colour[3] = {1, 1, 1};  /* the material's colour (VU1 address 0x13): particles are multiplied by it */

/* A mark (VIF1 MARK with an interrupt) makes the game send one texture to the GS and free that texture's place in a table (its handler 0064f470).
   Nobody looks at the GS's textures here: only the place is freed, without the interrupt and the copy */
#define SENDS_WAITING 0x832900u
static uint32_t last_mark = 0xFFFF;
static uint64_t n_marks;
static void mark_done(void)
{
    if (last_mark >= 0x400) return;
    const uint32_t none = 0;
    memcpy(hle_ram + SENDS_WAITING + 4 * last_mark, &none, 4); HLE_NOTE(hle_ram + SENDS_WAITING + 4 * last_mark, 4);
    last_mark = 0xFFFF;
    n_marks++;
}

/* A piece of the chain, read once. state: a draw's own part, GIF packets with the GS registers of its material, and the matrices of its bones.
   scan: may it stay behind? 0: no. Else (1 is given back) the marks and the GS's FINISH, once a frame, are waited for: the marks are in to->mark */
typedef struct { uint32_t mark[64], marks; } Waited;
static inline __attribute__((always_inline)) int chain_read(const uint8_t *p, uint32_t n, const int state, int scan, Waited *to)
{
    int stays = scan;                                                 /* (a FINISH still lets the rest of its tag be read: its marks count) */
    for (uint32_t o = 0; o + 16 <= n && (state || stays);) {
        const uint32_t tag = rd32(p + o), id = tag >> 28 & 7;
        if (tag >> 31 || (id != 1 && id != 3)) stays = 0;
        scan = stays;
        if (id != 1) { o += 16; continue; }                           /* a reference: a texture or a mesh */
        uint32_t end = o + 16 + (tag & 0xFFFF) * 16, q = o + 8;
        if (end > n) { end = n; stays = scan = 0; }
        while (q + 4 <= end && (state || scan)) {
            const uint32_t w = rd32(p + q), cmd = w >> 24 & 0x7F, imm = w & 0xFFFF, num = w >> 16 & 255 ? w >> 16 & 255 : 256;
            uint32_t size = 0;
            q += 4;
            if (cmd >= 0x60) size = (((cmd & 3) == 3 ? 2 * num : ((cmd >> 2 & 3) + 1) * (32u >> (cmd & 3)) * num / 8) + 3) & ~3u;
            else if (cmd == 0x50 || cmd == 0x51) size = 16 * (imm ? imm : 65536);
            else if (cmd == 0x20) size = 4;
            else if (cmd == 0x30 || cmd == 0x31) size = 16;
            else if (cmd == 0x4A) size = 8 * num;
            if (size > end - q) { stays = 0; break; }               /* cut by the tag's end: sent as it is */
            if (scan) {
                if (cmd == 6) stays = scan = 0;                       /* PATH3 masked: too */
                else if (scar_draw_marks) { if (cmd == 7) last_mark = imm; if (w >> 31) mark_done(); }
                else if (cmd == 7 || w >> 31) { if (to->marks == 60) stays = scan = 0; else to->mark[to->marks++] = cmd == 7 ? w : w & 0x80000000u; }
            }
            const int direct = cmd == 0x50 || cmd == 0x51;
            const int fixed = cmd == 0x6C && !(imm & 0x8000);         /* VU1's own copy of a packet it sends itself, or matrices */
            if (state && (direct || (fixed && num <= 16))) {
                uint32_t a = q;
                for (; a + 16 <= q + size; a += 16) {
                    const uint64_t v = rd64(p + a), reg = rd64(p + a + 8);
                    if (direct && reg >= 0x60 && reg <= 0x62) stays = 0;
                    if (reg == 0x4C && fixed && (v >> 32 & 0xFFFFFF) == 0xFFFFFF) { if (r_full) r_full = 2; break; }      /* from here on a pass that only writes alpha: not the state of the picture */
                    if (reg == 0x42) r_alpha = v;
                    else if (reg == 0x47) { r_test = v; if (v == 0x38002 && !fixed) { wiped = 1; wiped_in = 0; if (items + earlier) hud_on = 1; } }      /* only its sheets that clear the depth are drawn with this */
                    else if (reg == 0x40 && !fixed) r_scissor = v;
                    else if (reg == 0x4C && !fixed) r_frame = v;       /* (a second pass's in VU1's copy) */
                    else if (reg == 0x4E) r_zbuf = v;
                    else if ((reg == 8 || reg == 9) && !fixed) r_clamp = (uint8_t)(((v & 3) == 1) | ((v >> 2 & 3) == 1) << 1);
                    else if (reg == 0x4A) r_full = v & 1;
                    else if (reg == 0x3B && !fixed) texa = v & 255;
                    else if (reg == 0x43 && !fixed) {
                        shine_next = (v & 255) == 0x26;                /* shine = this colour - the shadows: it becomes the picture's alpha */
                        if ((v & 255) == 0x46) room_shade = texa / 128.0f; else if ((v & 255) == 0x56) room_shade = 0;       /* see shade_people() */
                    }
                    else if (reg == 1 && shine_next && !fixed) {      /* twice in a frame: 80h first, the shadows' buffer less its middle: not the shine */
                        shine_next = 0;
                        if ((v & 0xFFFFFF) != 0x808080) { shine = v & 255; shine_starts(); }
                    }
                }
            } else if (scan && direct)
                for (uint32_t a = q; a + 16 <= q + size; a += 16) { const uint64_t reg = rd64(p + a + 8); if (reg >= 0x60 && reg <= 0x62) stays = 0; }
            if (state) {
                if (cmd == 0x6C && imm == 0x13) { memcpy(r_colour, p + q, 12); r_clear = 1; if (num > 1 && num < 7) memcpy(&r_clear, p + q + 20, 4); }      /* (7 rows: distances there instead, leaves and the like) */
                if (fixed && (imm & 0x3FF) >= 0x380 && (imm & 0x3FF) + num <= 0x400)
                    memcpy(vu_bones[(imm & 0x3FF) - 0x380], p + q, 16 * num);
            }
            q += size;
        }
        o = end;
    }
    return stays;
}
void scar_draw_state(const uint8_t *p, uint32_t n) { chain_read(p, n, 1, 0, NULL); }

uint32_t scar_draw_send(uint8_t *p, uint32_t n, int is_loose)
{
    Waited w;
    int stays = 0;
    w.marks = 0;
    TIME_IN;
    if (is_loose) { scar_draw_loose(p, n); if (scar_draw_skip) stays = chain_read(p, n, 0, 1, &w); }
    else stays = chain_read(p, n, 1, scar_draw_skip != 0, &w);
    st.sends++;
    if (stays) {
        if (!w.marks) { n = 0; st.unsent++; }
        else {                                                        /* one tag; its own two words and whole quadwords of marks */
            while ((w.marks & 3) != 2) w.mark[w.marks++] = 0;
            const uint32_t tag[2] = {0x10000000u | (w.marks - 2) / 4, 0};
            memcpy(p, tag, 8);
            memcpy(p + 8, w.mark, 4 * w.marks);
            n = 8 + 4 * w.marks;
        }
    }
    TIME_OUT;
    return n;
}

/* drawn into the picture? not into the 16-bit buffers of shadows and effects. The picture's alpha is kept as the game keeps it: glass, the wet shine of
   streets and the halos of lamps are added by it. SHADE: the 32-bit buffer the shadows of trees on the ground are gathered in */
#define SHADE 0x167
static uint32_t in_shade(void) { return (r_frame & 0x1FF) == SHADE && (r_frame >> 24 & 0x3F) == 0; }
static int visible(void)
{
    return (r_frame >> 24 & 0x3F) != 0x0A && r_frame >> 32 != 0xFFFFFFFF;
}
/* the picture of the sky the sea mirrors: a small buffer of its own, 128 wide */
static int in_sky(void) { return (r_frame >> 16 & 63) == 2 && (r_frame >> 24 & 63) <= 1; }
static uint8_t mask_now(void) { return (r_frame >> 32 & 0xFFFFFF) == 0xFFFFFF ? 2 : r_frame >> 56 == 0xFF ? 1 : 0; }
typedef struct { uint32_t shader, sum, frame; uint64_t alpha, test, zbuf; float colour[3], clear; uint8_t full, clamp; } StateOf;
static StateOf state_of[4096];
#ifdef SCAR_BESIDE
static uint16_t learnt[1024];           /* entries written in this picture: at its end the other hand gets them */
static uint32_t learnts;
#endif
static int use_known;                  /* the draw being taken did not run: its state is state_of[known_k]'s */
static uint32_t known_k;

/* the scenery's list is walked twice; not 0: the second walk, where SpecularShader sends its shine */
#define SECOND 0x80ADF0u
static uint32_t shader_sum(uint32_t shader)
{
    uint32_t w[28];
    memcpy(w, hle_ram + shader, sizeof w);
    w[3] = w[5] = 0;                                                  /* its marks of being sent */
    return sum_words(0, w, 28);
}

int scar_draw_known(int kind, uint32_t ctx, uint32_t shader)
{
    if (!scar_draw_skip || kind < 3) return 0;
    if (!shader) shader = gw(RAM(ctx) + 1044);
    shader = RAM(shader);
    if (shader < 0x100000 || shader > HLE_RAM_SIZE - 256) return 0;
    known_k = ((shader >> 4) * 0x9E3779B1u >> 20) ^ (shine_on ? 0x800 : 0);      /* streets are drawn twice with one shader: themselves, then their shine */
    const uint32_t sum = shader_sum(shader) + shine_on;
    use_known = state_of[known_k].shader == shader && state_of[known_k].sum == sum && frame_no - state_of[known_k].frame < 16;
    if (use_known) st.known++;
    if (use_known && scar_draw_skip == 2) { use_known = 0; return 0; }
    if (!use_known) { state_of[known_k].shader = 0; state_of[known_k].sum = sum; }
    return use_known;
}

static void look(ScarItem *t, const uint64_t *own)                    /* own: the blending, when the material sends it by itself */
{
    const uint64_t live[3] = {r_alpha, r_test, r_zbuf};
    if (use_known) { r_alpha = state_of[known_k].alpha; r_test = state_of[known_k].test; r_zbuf = state_of[known_k].zbuf; }
    if (own) r_alpha = *own;
    const uint32_t code = r_alpha & 255;
    t->fix = (r_alpha >> 32 & 255) / 128.0f;
    if (((code & 3) == (code >> 2 & 3) && !(code >> 6)) || (code == 0x64 && t->fix > 0.98f)) t->blend = 0;
    else switch (code) {
    case 0x44: t->blend = 1; break;
    case 0x68: t->blend = r_test >> 14 & 1 && r_test >> 15 & 1 ? 5 : 2; break;      /* only where the picture's alpha is 128 or more: glass */
    case 0x58: t->blend = 5; t->fix = 1; break;
    case 0x42: t->blend = 3; break;
    case 0xA1: t->blend = 4; break;
    case 0x64: t->blend = 1; t->glass = 1; break;                     /* by the fixed factor */
    default: if (!st.odd_blend++) LOG("DRAW: blending %02x is not known: drawn as by alpha\n", (unsigned)code); t->blend = 1;
    }
    t->cut = 0;
    t->limit = 0;
    t->edges = 0;
    if (r_test & 1) {
        const uint32_t how = r_test >> 1 & 7;
        if (how == 5 || how == 6) {
            t->cut = 1;
            t->limit = (float)((r_test >> 4 & 255) + (how == 6));
            /* the GS paints the rest without depth: near the eye a second draw does (soft_edges); far away, and what does not blend, is cut at half. (Cut near
               nothing, the soft edges of far leaves hid what lies behind them: bright fringes) */
            const float soft = 64;
            if ((r_test >> 12 & 1) && t->limit > soft) { if (t->blend == 1) t->edges = (uint8_t)t->limit; t->limit = soft; }
        } else if (how != 1 && !st.odd_test++) LOG("DRAW: alpha test %x is not known: not applied\n", (unsigned)r_test);
    }
    t->mask = t->blend == 5 ? 1 : mask_now();
    /* glass of windows: what fails the test (nearly all of it) paints its colour alone, and the alpha stays the wall's, by which shadows go */
    if (t->blend == 1 && !t->mask && (r_test & 1) && (r_test >> 12 & 3) == 3) t->mask = 1;
    if (in_shade()) { t->blend = 6; t->fix = ground; t->mask = 0; }
    t->no_depth_write = r_zbuf >> 32 & 1;
    t->on_top = (r_test >> 17 & 3) == 1;
    t->full = use_known ? state_of[known_k].full : r_full;
    t->clamp = use_known ? state_of[known_k].clamp : r_clamp;
    r_alpha = live[0]; r_test = live[1]; r_zbuf = live[2];
}

/* the map in its corner is drawn inside a scissor, over a cleared depth */
#define WHOLE 0x01BF0000027F0000ull    /* 0 .. 639, 0 .. 447 */
static uint64_t scissor_now(void) { return use_known || !r_scissor ? WHOLE : r_scissor; }
/* the game's own widescreen: the byte its settings keep at +0x40. With it the game also prepares what lies at the sides of a wide picture: without it those things
   come and go there, because it leaves out all that the 4:3 picture does not show */
BOTH(int scar_draw_wide, wide);
static void wide_look(void) { const uint32_t a = RAM(gw(0x809E08)); scar_draw_wide = a > 0x100000 && a < HLE_RAM_SIZE - 0x44 && hle_ram[a + 0x40] == 1; }
static float hud_side(float left, float right, float top);
static int map_cut[4], map_seen;
static void cut_out(ScarItem *t)
{
    const uint64_t s = scissor_now();
    t->scissored = s != WHOLE;
    for (int j = 0; j < 4; j++) t->scissor[j] = (int16_t)(s >> 16 * j & 0x7FF);
    if (!t->scissored) return;
    if (scar_draw_wide) for (int j = 0; j < 2; j++) t->scissor[j] = (int16_t)floorf((t->scissor[j] + j - 320) * (4 / 3.0f) + 320.5f - j);
    const float by = hud_side(t->scissor[0] / 320.0f - 1, t->scissor[1] / 320.0f - 1, 1 - t->scissor[2] / 224.0f);
    t->scissor[0] += (int16_t)(by * 320 + (by < 0 ? -0.5f : 0.5f)); t->scissor[1] += (int16_t)(by * 320 + (by < 0 ? -0.5f : 0.5f));
    if (t->scissor[2] < 224) return;                                  /* the game cuts other things too: the map is in the lower half */
    for (int j = 0; j < 4; j++) map_cut[j] = t->scissor[j];
    map_seen = 1;
}
/* a sheet over the picture, as far away as can be */
static ScarItem *sheet(uint8_t alpha)
{
    if (passings == sizeof now->passing / sizeof *now->passing || clips == CLIPS || items + 1 >= ITEMS) { st.lost++; return NULL; }
    ScarMesh *m = &now->passing[passings];
    memset(m, 0, sizeof *m);
    m->v = scar_be_alloc_frame(4 * sizeof *m->v);
    m->i = scar_be_alloc_frame(6 * sizeof *m->i);
    if (!m->v || !m->i) { st.lost++; return NULL; }
    static const uint16_t two[6] = {0, 1, 2, 2, 1, 3};
    memset(m->v, 0, 4 * sizeof *m->v);
    for (int k = 0; k < 4; k++) { m->v[k].p[0] = k & 1 ? 2 : -2; m->v[k].p[1] = k & 2 ? 2 : -2; m->v[k].c[3] = alpha; }
    memcpy(m->i, two, sizeof two);
    m->vn = 4; m->in = 6; m->scale = 1;
    ScarItem *t = item_nth(items);
    memset(t, 0, sizeof *t);
    float (*own)[4] = now->clip[clips++];
    memset(own, 0, sizeof now->clip[0]);
    memset(clip_from, 255, sizeof clip_from);
    own[0][0] = own[1][1] = own[3][3] = 1e6f;
    own[3][2] = 0.999999e6f;
    t->clip = (const float (*)[4])own;
    t->mesh = m;
    t->on_top = 1;
    t->fade[0] = t->fade[1] = t->tint[0] = t->tint[1] = t->tint[2] = 1;
    for (int j = 0; j < 4; j++) t->cam[j][j] = 1;
    passings++;
    items++;
    return t;
}
/* before a draw that looks at the depth, after the game cleared it: seen through (alpha 0). Not at the start of a frame */
static void wipe(void)
{
    const uint64_t s = scissor_now();
    const int first = items + earlier == 0;
    if (!wiped || first || s == wiped_in) { if (first) wiped = 0; return; }
    ScarItem *t = sheet(0);
    if (!t) return;
    t->blend = 1;
    t->mask = 1;
    t->blank = 1;
    cut_out(t);
    st.wipes++;
    if (s == WHOLE) wiped = 0; else wiped_in = s;
}
/* The shadows of people, cars and things. The game sends their volumes after the scenery: the silhouette as the light sees it, pulled away from the light. The
   PS2 counts in a 16-bit buffer the faces behind the scenery, + 1 those that look at us, - 1 the others (it turns the
   depth over before them): it is right too when we stand in the shadow of a house ourselves, whose near faces nobody sees, and the sky has none behind it; where the count is not 0 the light does not
   reach, and a sheet makes the picture darker by its alpha, in which the scenery left how much of its light is light 0's (vs_lit). Things that stand still have
   a mesh of their own (kind 1), those that move are worked out in each frame and come in pieces with their vertices (kind 2) */
#define VOLUME_MAX 6000
static int volumes;                    /* some in this frame, the sheet not yet over them */
static int volume_on;                  /* the loose pieces that come are a volume's */
static float (*volume_x)[3];
static uint32_t volume_n;
static ScarItem volume;
static void bounds_of(const float (*x)[3], uint32_t n, float lo[4], float hi[4])      /* the fourth of each is nothing */
{
#ifdef __ARM_NEON
    float32x4_t a = vcombine_f32(vld1_f32(x[0]), vld1_dup_f32(x[0] + 2)), b = a;
    for (uint32_t k = 1; k < n; k++) {
        const float32x4_t v = vcombine_f32(vld1_f32(x[k]), vld1_dup_f32(x[k] + 2));
        a = vminq_f32(a, v);
        b = vmaxq_f32(b, v);
    }
    vst1q_f32(lo, a);
    vst1q_f32(hi, b);
#else
    for (int j = 0; j < 3; j++) {
        lo[j] = hi[j] = x[0][j];
        for (uint32_t k = 1; k < n; k++) { if (x[k][j] < lo[j]) lo[j] = x[k][j]; if (x[k][j] > hi[j]) hi[j] = x[k][j]; }
    }
#endif
}
/* by: 1 / the mesh's scale: a division takes the Vita's processor 15 cycles, and each point has three. The places are at most one step (1/32000 of half the
   mesh) from what dividing gives */
static void places_out(ScarVertex *to, const float (*x)[3], uint32_t n, const float origin[3], float by)
{
    ScarVertex v;
    memset(&v, 0, sizeof v);
#ifdef __ARM_NEON
    const float32x4_t o = {origin[0], origin[1], origin[2], 0};
    for (uint32_t k = 0; k < n; k++) {
        const float32x4_t p = vcombine_f32(vld1_f32(x[k]), vld1_lane_f32(x[k] + 2, vdup_n_f32(0), 0));
        vst1_s16(v.p, vmovn_s32(vcvtq_s32_f32(vmulq_n_f32(vsubq_f32(p, o), by))));
        to[k] = v;
    }
#else
    for (uint32_t k = 0; k < n; k++) {
        for (int j = 0; j < 3; j++) v.p[j] = (int16_t)((x[k][j] - origin[j]) * by);
        to[k] = v;
    }
#endif
}
/* a volume that is worked out in this frame: its places, and the corners of its triangles (NULL: one after the other) */
static void volume_put(const float (*x)[3], uint32_t n, uint16_t *i, uint32_t in)
{
    if (passings == sizeof now->passing / sizeof *now->passing || items + 2 >= ITEMS) { st.lost++; return; }
    ScarMesh *m = &now->passing[passings];
    memset(m, 0, sizeof *m);
    m->v = scar_be_alloc_frame(n * sizeof *m->v);
    m->i = i ? i : scar_be_alloc_frame(n * sizeof *m->i);
    if (!m->v || !m->i) { st.lost++; return; }
    float lo[4], hi[4], half = 1e-3f;
    bounds_of(x, n, lo, hi);
    for (int j = 0; j < 3; j++) {
        m->origin[j] = (lo[j] + hi[j]) / 2;
        if ((hi[j] - lo[j]) / 2 > half) half = (hi[j] - lo[j]) / 2;
    }
    if (!(half < 1e6f)) return;
    m->scale = half / 32000;
    m->uv_scale = 1;
    places_out(m->v, x, n, m->origin, 1 / m->scale);
    if (!i) for (uint32_t k = 0; k < n; k++) m->i[k] = (uint16_t)k;
    m->vn = n;
    m->in = in;
    ScarItem *t = item_nth(items++);
    *t = volume;
    t->mesh = m;
    passings++;
    volumes = 1;
    st.volumes++;
}
static void volume_out(void)
{
    const uint32_t n = volume_n;
    volume_n = 0;
    if (n) volume_put((const float (*)[3])volume_x, n, NULL, n);
}
static void volume_take(const float (*x)[4], uint32_t n)
{
    if (!volume_x) volume_x = malloc(VOLUME_MAX * sizeof *volume_x);
    if (!volume_x) return;
    if (volume_n + n > VOLUME_MAX) volume_out();
    for (uint32_t k = 0; k + 2 < n; k += 3) for (int e = 0; e < 3; e++) memcpy(volume_x[volume_n++], x[k + e], 12);
}
static void volume_begin(int kind, uint32_t ctx, uint32_t buffer);
/* the volume of the shadow of something that moves, straight from its outline: edge: pairs of points, face: threes, those that look at the light; clean_math.c makes
   the triangles. 0: too large, nothing done */
int scar_draw_volume(uint32_t ctx, const float (*point)[4], const float away[3], const int16_t (*edge)[2], uint32_t edges, const int16_t (*face)[3], uint32_t faces)
{
    static float x[VOLUME_MAX][3];
    if (edges > VOLUME_MAX || faces > VOLUME_MAX || 6 * (edges + faces) > VOLUME_MAX) return 0;
    TIME_IN;
    volume_begin(2, RAM(ctx), 0);
    uint16_t *i = volume_on && items + 2 < ITEMS && passings < sizeof now->passing / sizeof *now->passing ? scar_be_alloc_frame(6 * (edges + faces) * sizeof *i) : NULL;
    volume_on = 0;
    if (!i) { st.lost++; TIME_OUT; return 1; }
    int in;
    const int n = clean_shadow_volume(x, i, &in, point, away, edge, (int)edges, face, (int)faces, VOLUME_MAX, 6 * (int)(edges + faces));
    if (n) volume_put((const float (*)[3])x, (uint32_t)n, i, (uint32_t)in);
    TIME_OUT;
    return n > 0;
}
static void shade_people(void)                                        /* what comes next is not a volume */
{
    volume_out();
    volume_on = 0;
    if (!volumes) return;
    volumes = 0;
    ScarItem *t = sheet(0);
    if (!t) return;
    t->shadow = 2;
    t->fix = shine / 128.0f;                                          /* (of the last frame, still: it goes with the hour) */
    /* In rooms the PS2 does not ask the picture's alpha: the sheet's own is one number (TEXA, 70 of 128) and it leaves the picture's as it is. By the alpha, which
       in rooms is not light 0's share of anything, a shadow took nothing from what was "whole" at 128, and all of the light, black, from what a texture had made 127 */
    if (room_shade > 0) {
        t->blend = 1;
        t->limit = room_shade < 1 ? room_shade : 1;
        for (int k = 0; k < 4; k++) ((ScarVertex *)t->mesh->v)[k].c[3] = (uint8_t)(t->limit * 128 + 0.5f);
        room_shade = 0;
    }
    t->mask = 1;
    t->no_depth_write = 1;
}
/* after the scenery: the picture's alpha becomes how much the ground may shine, less where the shadows drawn next fall */
static void shine_starts(void)
{
    if (shine_on || !items) return;
    shade_people();
    ScarItem *t = sheet(shine);
    if (!t) return;
    t->mask = 2;
    t->no_depth_write = 1;
    shine_on = 1;
}

/* The sun, its ring and the glow of lamps: a square makes the picture's alpha 0, a second one, that looks at the depth, 64 where nothing hides it. Then the
   game shrinks that rectangle step by step to 2 x 2 points, spreads the result, the mean, over the whole picture, and adds the glow by it: the glow has one
   strength everywhere, how much of the square is seen / 2. In a room nothing is seen and there is no glow (title screen). Here the two squares paint nothing,
   the back end counts their points (ScarItem.flare), and the glow takes its strength from that */
static int flares;                     /* pairs of squares in this frame */
static const ScarTexture *flare_tex;   /* of the last pair; its strength */
static float flare_most;
static void flare_of(ScarItem *t, uint8_t alpha)
{
    if (t->mask == 2 && t->blend == 0 && t->mesh->in == 6) {
        if (t->on_top && alpha == 0 && flares < SCAR_FLARES) { t->flare = 1; flare_tex = t->tex; flare_most = 0; flares++; }
        else if (!t->on_top && alpha && flares && flare_tex == t->tex && flare_most == 0) { t->flare = 2; flare_most = alpha / 128.0f; }
        else return;
        t->mask = 3;
    } else if (t->blend == 5 && t->mask == 1 && t->on_top && flares && flare_tex == t->tex && flare_most > 0) {
        t->flare = 3;
        t->blend = 2;
        t->fix = flare_most;
    } else return;
    t->flare_k = (uint8_t)(flares - 1);
}

/* ------------------------------------------------------------------ the map and the meter */
/* scar_draw_hud, --native-hud 0: as on the PS2: inside the 4:3 picture, its small textures as they are */
/* hud_on: the scenery of this frame is over (the game cleared the depth), what comes is laid over it */
BOTH(int map_shown, map_shown);                  /* the map itself is on the screen */
BOTH(int hud_shown, hud_shown);                  /* the map or the meter is on the screen: no cutscene, menu or question */
static int map_framed;
/* the game's list of the parts of the screen: a name at +4, shown: bit 0 at +100 */
static void hud_look(void)
{
    static uint32_t part[2];
    static const char *const name[2] = {"EHE_METER_BALLS", "EHE_MAP_HUD"};
    if (frame_no % 64 == 0) {
        const uint32_t from = RAM(gw(gw(0x81DFE8) + 8)), to = RAM(gw(gw(0x81DFE8) + 12));
        part[0] = part[1] = 0;
        for (uint32_t a = from; a > 0x100000 && a < to && a < from + 400; a += 4) {
            const uint32_t o = RAM(gw(a)), n = o > 0x100000 ? RAM(gw(o + 4)) : 0;
            for (int k = 0; k < 2; k++) if (n > 0x100000 && n < HLE_RAM_SIZE - 32 && !strcmp((const char *)hle_ram + n, name[k])) part[k] = o;
        }
    }
    hud_shown = map_shown = 0;
    for (int k = 0; k < 2; k++) if (part[k] && (hle_ram[part[k] + 100] & 1)) { hud_shown = 1; if (k) map_shown = 1; }
    /* a map over the whole screen (BUSINESS, the travel map) withdraws the leave of all the other parts, bit 2: nothing of it goes aside */
    if (part[0] && !(hle_ram[part[0] + 100] & 4)) hud_shown = 0;
    hud_on = map_seen = map_framed = 0;
}
/* a thing of the lower third that lies wholly on one side goes to that edge of the wide picture; in halves of the 4:3 picture */
static float hud_side(float left, float right, float top)
{
    if (!scar_draw_hud || !hud_on || !hud_shown || top > -0.3f) return 0;
    return right < -0.08f ? -1 / 3.0f : left > 0.08f ? 1 / 3.0f : 0;
}
static const float (*clip_moved(const float (*clip)[4], float by))[4]
{
    static const float (*from)[4], (*to)[4];
    static float moved;
    static uint32_t when;
    if (when == frame_no && from == clip && moved == by) return to;
    if (clips == CLIPS) return clip;
    float (*own)[4] = now->clip[clips++];
    memcpy(own, clip, 64);
    memset(clip_from, 255, sizeof clip_from);
    for (int i = 0; i < 4; i++) own[i][0] += by * own[i][3];
    when = frame_no; from = clip; moved = by; to = (const float (*)[4])own;
    return to;
}

/* ------------------------------------------------------------------ meshes */
static uint32_t sum_of(const uint8_t *p, uint32_t n)
{
    uint32_t h = sum_words(n * 0x9E3779B1u, p, (n <= 2048 ? n : 128) / 4);
    if (n > 2048) for (uint32_t k = 1; k <= 12; k++) h = (h ^ rd32(p + (n - 4) / 12 * k / 4 * 4)) * 0x01000193u;
    return h;
}

BOTH(ScarVertex *tv, tv);                 /* one mesh being made */
BOTH(ScarSkinVertex *ts, ts);
BOTH(float *tuv, tuv);
BOTH(float tuv_max, tuv_max);
BOTH(float *tpos, tpos);     /* tpos: positions of the meshes kept as floats */
BOTH(uint16_t *ti, ti);

typedef struct { uint32_t n, prim; float scale[4]; struct { const uint8_t *p; uint8_t form; } row[16]; int last; } Batch;

#define GONE 2u                        /* the address of an entry that was forgotten: its place is taken again by the next new one that comes by */
#define UPPER 1u                       /* in ScarMesh.addr: made of the block's second layer */
/* the weights are kept as: the first; the second and third as parts of the first; the fourth as part of the third */
static void skin_out(ScarMesh *m, const Batch *b)
{
    const uint8_t *uv = NULL, *nrm = NULL, *pos = NULL, *bone = NULL, *wgt = NULL;
    for (int a = 0; a <= b->last; a++) switch (b->row[a].p ? b->row[a].form : 0) {
    case 4: uv = b->row[a].p; break;
    case 0xA: nrm = b->row[a].p; break;
    case 9: pos = b->row[a].p; break;
    case 0xE: bone = b->row[a].p; break;
    case 0xD: wgt = b->row[a].p; break;
    }
    if (!uv || !nrm || !pos || !bone || !wgt || b->prim != 4 || m->vn + b->n > MAX_V || (m->vn && m->scale != b->scale[0])) { m->bad = 1; return; }
    m->scale = b->scale[0];
    m->normal_scale = b->scale[1];
    m->skinned = m->lit = 1;
    ScarSkinVertex *v = ts + m->vn;
    float *t = tuv + 2 * m->vn;
    for (uint32_t k = 0; k < b->n; k++) {
        int16_t q[4];
        memcpy(v[k].p, pos + 6 * k, 6);
        v[k].p[3] = 0;
        memcpy(v[k].n, nrm + 3 * k, 3);
        v[k].n[3] = 0;
        memcpy(t + 2 * k, uv + 8 * k, 8);
        for (int j = 0; j < 2; j++) { const float f = t[2 * k + j] < 0 ? -t[2 * k + j] : t[2 * k + j]; if (f > tuv_max) tuv_max = f; }
        memcpy(q, wgt + 8 * k, 8);
        const float w0 = q[0] / 4096.0f, w2 = w0 * q[2] / 4096.0f, w[4] = {w0, w0 * q[1] / 4096.0f, w2, w2 * q[3] / 4096.0f};
        const float sum = w[0] + w[1] + w[2] + w[3];
        int left = 255;
        for (int j = 3; j >= 0; j--) {
            const uint32_t at = bone[4 * k + j] / 4;
            if (at >= SCAR_BONES) { m->bad = 1; return; }
            v[k].bone[j] = at;
            v[k].weight[j] = j ? (uint8_t)(sum > 0 ? w[j] / sum * 255 + 0.5f : 0) : left < 0 ? 0 : left;
            left -= v[k].weight[j];
        }
        m->wounds[v[k].p[2] >= 0] |= 1u << v[k].bone[0];
    }
    for (uint32_t k = 0; k + 2 < b->n; k++) {
        if (rd32(uv + 8 * (k + 2)) & 1) continue;                    /* a new strip begins */
        if (!memcmp(v[k].p, v[k + 1].p, 6) || !memcmp(v[k + 1].p, v[k + 2].p, 6) || !memcmp(v[k].p, v[k + 2].p, 6)) continue;
        for (int j = 0; j < 3; j++) ti[m->in++] = (uint16_t)(m->vn + k + j);
    }
    m->vn += b->n;
}

/* small things: s t, normal and position as floats, no colour */
static void float_out(ScarMesh *m, const Batch *b)
{
    const uint8_t *uv = NULL, *nrm = NULL, *pos = NULL;
    for (int a = 0; a <= b->last; a++) {
        if (!b->row[a].p) continue;
        if (b->row[a].form == 4) uv = b->row[a].p;
        else if (b->row[a].form == 8) { nrm = pos; pos = b->row[a].p; }
        else { m->bad = 1; return; }
    }
    if (!pos || !nrm || !uv || m->vn + b->n > MAX_V || (m->vn && !m->floats)) { m->bad = 1; return; }
    m->floats = m->lit = 1;
    m->normal_scale = 1 / 127.0f;
    for (uint32_t k = 0; k < b->n; k++) {
        float n[3];
        ScarVertex *v = tv + m->vn + k;
        memcpy(tuv + 2 * (m->vn + k), uv + 8 * k, 8);
        memcpy(tpos + 3 * (m->vn + k), pos + 12 * k, 12);
        memcpy(n, nrm + 12 * k, 12);
        for (int j = 0; j < 3; j++) v->c[j] = (uint8_t)(int8_t)(n[j] > 1 ? 127 : n[j] < -1 ? -127 : n[j] * 127);
        v->c[3] = 0;
    }
    const uint32_t step = b->prim == 3 ? 3 : 1;
    for (uint32_t k = 0; k + 2 < b->n; k += step) {
        if (rd32(uv + 8 * (k + 2)) & 1) continue;
        if (!memcmp(pos + 12 * k, pos + 12 * k + 12, 12) || !memcmp(pos + 12 * k + 12, pos + 12 * k + 24, 12) || !memcmp(pos + 12 * k, pos + 12 * k + 24, 12)) continue;
        for (int j = 0; j < 3; j++) ti[m->in++] = (uint16_t)(m->vn + k + j);
    }
    m->vn += b->n;
}

static void colour_out(uint8_t o[4], const uint8_t *c, uint32_t k, int c16)
{
    if (!c16) { memcpy(o, c + 4 * k, 4); return; }
    const unsigned x = c[2 * k] | c[2 * k + 1] << 8;
    for (int j = 0; j < 3; j++) o[j] = (x >> 5 * j & 31) * 8;
    o[3] = x >> 15 ? 128 : 0;
}

static void batch_out(ScarMesh *m, const Batch *b)
{
    const uint8_t *pos = NULL, *col = NULL, *uv = NULL, *nrm = NULL, *day = NULL, *strip = NULL, *pair = NULL;
    int wide = 0, col16 = 0;
    if (b->last < 0) return;
    if (b->row[b->last].form == 8) { float_out(m, b); return; }
    if (m->floats) { m->bad = 1; return; }
    /* parts of cars: s t, s t of the paint, how a wreck moves the position and the normal (not used here yet: always whole), normal, position */
    const int part = b->last == 9 && b->row[4].form == 5 && b->row[5].form == 5 && b->row[6].form == 9 && b->row[7].form == 0xA && b->row[8].form == 0xA && b->row[9].form == 9;
    /* two textures one over the other (LayeredShader, LightmapShader): s t of each; then, when lit, how much of light 0 comes there and how much the second covers */
    const int two = !part && b->last > 5 && b->row[4].form == 5 && b->row[5].form == 5;
    const int upper = m->addr & UPPER;
    if (part) { uv = b->row[4].p; nrm = b->row[8].p; pos = b->row[9].p; wide = 1; }
    for (int a = 0; a <= b->last && !part; a++) {
        const uint8_t *p = b->row[a].p;
        const int f = b->row[a].form;
        if (!p) continue;
        if (f == 0xD) { skin_out(m, b); return; }
        if (a == b->last) { pos = p; wide = f == 9; if (f != 9 && f != 10) { m->bad = 1; return; } }
        else if (f == 5) uv = p;
        else if (f == 2) strip = p;                                  /* no texture: the marks of new strips are bytes of their own */
        else if (f == 4) { for (a++; a <= b->last && b->row[a].form != 0xD; a++) {} if (a > b->last) m->bad = 1; else skin_out(m, b); return; }
        else if (f == 0xE || f == 0xF) { if (col && col16 != (f == 0xF)) { m->bad = 1; return; } day = col; col = p; col16 = f == 0xF; }
        else if (f == 0xA) nrm = p;
        else if (f == 6 && two) pair = p;
    }
    if (upper && !two) { m->bad = 1; return; }
    if (two) { uv = b->row[upper ? 5 : 4].p; m->layered = 1; }
    if (!pos || m->vn + b->n > MAX_V) { m->bad = 1; return; }
    const float uv_scale = b->scale[part ? 1 : two && !upper ? 2 : 3];                    /* (seen in what the game's own VU1 program for cars makes of a part) */
    if (!nrm || !two || col) pair = NULL;
    const int mixed = pair ? 1 : !nrm || !col ? 0 : day ? 2 : 1;
    if (m->vn && m->mixed != mixed) { m->bad = 1; return; }
    m->mixed = mixed;
    if (!m->vn) {
        m->scale = b->scale[0]; m->normal_scale = part ? 1 / 127.0f : b->scale[1]; m->uv_scale = uv_scale;
        m->lit = nrm != NULL;
    } else if (m->scale != b->scale[0] || m->uv_scale != uv_scale || m->lit != (nrm != NULL)) { m->bad = 1; return; }
    if (mixed) {                                                      /* the walls and floors outside: lit, and a colour for the night in most */
        ScarSkinVertex *q = ts + m->vn;
        for (uint32_t k = 0; k < b->n; k++) {
            uint8_t c[4];
            if (wide) memcpy(q[k].p, pos + 6 * k, 6);
            else for (int j = 0; j < 3; j++) q[k].p[j] = (int8_t)pos[3 * k + j];
            q[k].p[3] = 0;
            if (uv) memcpy(q[k].uv, uv + 4 * k, 4); else q[k].uv[0] = q[k].uv[1] = 0;
            memcpy(q[k].n, nrm + 3 * k, 3);
            q[k].n[3] = 0;
            if (pair) {                                               /* (both layers in this form, so that their depths are the same to the last bit) */
                q[k].n[3] = (int8_t)((pair[2 * k] - 255) * 127 / 255);
                memset(q[k].weight, 128, 4);
                if (upper) q[k].weight[3] = pair[2 * k + 1];
                memset(q[k].bone, 255, 4);
                continue;
            }
            colour_out(c, col, k, col16);
            memcpy(q[k].weight, c, 4);
            if (day) colour_out(c, day, k, col16);
            memcpy(q[k].bone, c, 4);
        }
        const uint32_t step = b->prim == 3 ? 3 : 1;
        for (uint32_t k = 0; k + 2 < b->n; k += step) {
            if (uv && q[k + 2].uv[0] & 1) continue;
            if (!memcmp(q[k].p, q[k + 1].p, 6) || !memcmp(q[k + 1].p, q[k + 2].p, 6) || !memcmp(q[k].p, q[k + 2].p, 6)) continue;
            for (int j = 0; j < 3; j++) ti[m->in++] = (uint16_t)(m->vn + k + j);
        }
        m->vn += b->n;
        return;
    }
    ScarVertex *v = tv + m->vn;
    for (uint32_t k = 0; k < b->n; k++) {
        if (wide) memcpy(v[k].p, pos + 6 * k, 6);
        else for (int j = 0; j < 3; j++) v[k].p[j] = (int8_t)pos[3 * k + j];
        v[k].p[3] = 0;
        if (uv) memcpy(v[k].uv, uv + 4 * k, 4); else v[k].uv[0] = v[k].uv[1] = 0;
        if (nrm) { memcpy(v[k].c, nrm + 3 * k, 3); v[k].c[3] = 0; }
        else if (!col) memset(v[k].c, 128, 4);
        else colour_out(v[k].c, col, k, col16);
    }
    const uint32_t step = b->prim == 3 ? 3 : 1;
    for (uint32_t k = 0; k + 2 < b->n; k += step) {
        if (uv ? v[k + 2].uv[0] & 1 : strip && strip[k + 2] & 1) continue;     /* a new strip begins */
        if (!memcmp(v[k].p, v[k + 1].p, 6) || !memcmp(v[k + 1].p, v[k + 2].p, 6) || !memcmp(v[k].p, v[k + 2].p, 6)) continue;
        for (int j = 0; j < 3; j++) ti[m->in++] = (uint16_t)(m->vn + k + j);
    }
    m->vn += b->n;
}

/* the game's strips give the point where two of them meet twice or more: one of each is kept, and the triangles, in their order, point to it. The same picture for
   fewer runs of the vertex shader. (One that only differs in the mark of a new strip, in s, is another) */
static void points_joined(ScarMesh *m, void *points, size_t each)
{
    static uint16_t *first, *now_at;                                  /* by hash: a kept point, plus 1; where each point went */
    enum { SLOTS = 32768 };
    if (!first) { first = malloc(SLOTS * sizeof *first); now_at = malloc((MAX_V + 256) * sizeof *now_at); }
    if (!first || !now_at) return;
    uint32_t slots = 64, kept = 0;
    while (slots < 2 * m->vn && slots < SLOTS) slots *= 2;
    if (m->vn > slots - slots / 8) return;
    memset(first, 0, slots * sizeof *first);
    uint8_t *const p = points;
    for (uint32_t k = 0; k < m->vn; k++) {
        const uint8_t *q = p + k * each;
        uint32_t h = 0, w;
        for (size_t j = 0; j < each; j += 4) { memcpy(&w, q + j, 4); h = (h ^ w) * 0x9E3779B1u; h ^= h >> 15; }
        uint32_t at = h & (slots - 1);
        while (first[at] && memcmp(p + (first[at] - 1u) * each, q, each)) at = (at + 1) & (slots - 1);
        if (!first[at]) {
            if (kept != k) memcpy(p + kept * each, q, each);
            first[at] = (uint16_t)++kept;
        }
        now_at[k] = (uint16_t)(first[at] - 1);
    }
    for (uint32_t k = 0; k < m->in; k++) ti[k] = now_at[ti[k]];
    m->vn = kept;
}

static void mesh_make(ScarMesh *m, const uint8_t *p, int transient)
{
    static Batch b;
    if (!tv) {
        tv = malloc((MAX_V + 256) * sizeof *tv);
        ti = malloc((MAX_V + 256) * 3 * sizeof *ti);
        ts = malloc((MAX_V + 256) * sizeof *ts);
        tuv = malloc((MAX_V + 256) * 2 * sizeof *tuv);
        tpos = malloc((MAX_V + 256) * 3 * sizeof *tpos);
        if (!tv || !ti || !ts || !tuv || !tpos) hle_die(NULL, "no memory for the meshes");
    }
    m->vn = m->in = 0;
    mesh_drop(m);
    m->bone_base = 0;
    m->wounds[0] = m->wounds[1] = 0;
    tuv_max = 1e-6f;
    m->lit = m->skinned = m->bad = m->floats = m->mixed = m->layered = 0;
    for (int j = 0; j < 3; j++) { m->bounds[j] = 1e30f; m->bounds[3 + j] = -1e30f; }
    memset(m->origin, 0, sizeof m->origin);
    b.last = -1;
    for (uint32_t o = 0; o + 4 <= m->size && !m->bad;) {
        const uint32_t w = rd32(p + o), cmd = w >> 24 & 0x7F, imm = w & 0xFFFF;
        uint32_t n = w >> 16 & 255, bytes = 0;
        o += 4;
        if (cmd >= 0x60) {
            if (!n) n = 256;
            bytes = ((cmd & 3) == 3 ? 2 * n : ((cmd >> 2 & 3) + 1) * (32u >> (cmd & 3)) * n / 8) + 3;
            bytes &= ~3u;
        } else switch (cmd) {
        case 0x20: bytes = 4; break;
        case 0x30: case 0x31: bytes = 16; break;
        case 0x4A: bytes = 8 * (n ? n : 256); break;
        case 0x50: case 0x51: bytes = 16 * (imm ? imm : 65536); break;
        }
        if (bytes > m->size - o) { m->bad = 1; break; }
        const uint32_t a = imm & 0x3FF, form = cmd & 15;
        if (cmd == 0x30) m->bone_base = rd32(p + o);
        if (cmd >= 0x60) {
            if (!(imm & 0x8000)) { if (a == 0x11 && form == 0xC) memcpy(m->origin, p + o, 12); }
            else if (!a && form == 0xC && n == 4) {
                batch_out(m, &b);
                memset(&b, 0, sizeof b);
                b.last = -1;
                b.n = rd32(p + o) & 255;
                memcpy(b.scale, p + o + 32, 16);
                float ball[4];
                memcpy(ball, p + o + 16, 16);
                for (int j = 0; j < 3; j++) {
                    if (ball[j] - ball[3] < m->bounds[j]) m->bounds[j] = ball[j] - ball[3];
                    if (ball[j] + ball[3] > m->bounds[3 + j]) m->bounds[3 + j] = ball[j] + ball[3];
                }
                b.prim = rd64(p + o + 48) >> 47 & 7;
                if (b.prim != 3 && b.prim != 4) m->bad = 1;
            } else if (a < 16 && n >= b.n) {
                b.row[a].p = p + o;
                b.row[a].form = form;
                if ((int)a > b.last) b.last = a;
            } else m->bad = 1;
        }
        o += bytes;
    }
    if (!m->bad) batch_out(m, &b);
    if (m->skinned && (m->bone_base < 0x380 || m->bone_base >= 0x400)) m->bad = 1;
    if (m->bad) {
        if (st.odd_mesh++ < 40) LOG("DRAW: the block at %08x (%u bytes) is not a mesh known here: not drawn\n", (unsigned)m->addr, (unsigned)m->size);
        m->in = 0;
    }
    if (!m->in) return;
    if (m->floats) {
        float big = 1e-6f, wide = 1e-6f;
        for (uint32_t k = 0; k < 3 * m->vn; k++) { const float f = tpos[k] < 0 ? -tpos[k] : tpos[k]; if (f > big) big = f; }
        for (uint32_t k = 0; k < 2 * m->vn; k++) { const float f = tuv[k] < 0 ? -tuv[k] : tuv[k]; if (f > wide) wide = f; }
        m->scale = big / 32000;
        m->uv_scale = wide / 32000;
        for (uint32_t k = 0; k < m->vn; k++) {
            for (int j = 0; j < 3; j++) tv[k].p[j] = (int16_t)(tpos[3 * k + j] / m->scale);
            for (int j = 0; j < 2; j++) tv[k].uv[j] = (int16_t)(tuv[2 * k + j] / m->uv_scale);
            tv[k].p[3] = 0;
        }
    }
    if (m->skinned) {
        m->uv_scale = tuv_max / 32000;
        for (uint32_t k = 0; k < m->vn; k++) for (int j = 0; j < 2; j++) ts[k].uv[j] = (int16_t)(tuv[2 * k + j] / m->uv_scale);
    }
    const int big = m->skinned || m->mixed;
    if ((scar_be_cuts & 4) && !transient) points_joined(m, big ? (void *)ts : (void *)tv, big ? sizeof *ts : sizeof *tv);
    const size_t nv = m->vn * (big ? sizeof *ts : sizeof *tv), ni = m->in * sizeof *ti;
    void *to = transient ? scar_be_alloc_frame(nv) : scar_be_alloc(0, nv);
    m->i = transient ? scar_be_alloc_frame(ni) : scar_be_alloc(0, ni);
    if (!transient) { m->room[0] = to ? nv : 0; m->room[1] = m->i ? ni : 0; }
    if (!to || !m->i) {
        if (big) m->sv = to; else m->v = to;
        mesh_drop(m);
        if (!transient) no_room = 1;
        m->in = 0; m->seen = m->sum; m->sum = ~m->sum;
        return;
    }
    memcpy(to, big ? (const void *)ts : (const void *)tv, nv);
    if (big) m->sv = to; else m->v = to;
    memcpy(m->i, ti, ni);
    st.made++;
}

static const ScarMesh *mesh_find(uint32_t addr, uint32_t size)         /* addr | UPPER: the second layer of the block there */
{
    uint32_t k = MESH_AT(addr);
    uint32_t gone = MESHES;
    while (mesh[k].addr && mesh[k].addr != addr) { if (mesh[k].addr == GONE && gone == MESHES) gone = k; k = (k + 1) & (MESHES - 1); }
    if (!mesh[k].addr && gone != MESHES) { memset(&mesh[k = gone], 0, sizeof mesh[k]); meshes--; }      /* (counted again below) */
    ScarMesh *m = &mesh[k];
    const uint8_t *p = hle_ram + (addr & ~UPPER);
    const uint32_t head = sum_words(size, p + 16, 28);                /* its first batch: count, sphere, scale, some vertices */
    /* small ones the game may write each frame (blood, letters): read whole until 32 looks in a row find them the same, then now and then as the large ones.
       Those until 4 do: a block still being loaded has its start already, and was kept, half or empty, for 16 frames */
    if (m->addr && m->size == size && m->head == head && m->calm >= (size > 2048 ? 4 : 32) && (frame_no + k) % (size > 2048 ? 16 : 8)) { m->used = frame_no; return m; }
    const uint32_t sum = sum_of(p, size);                             /* all of it now and then */
    if (m->addr && m->size == size && m->sum == sum) { if (m->calm < 32 && m->used != frame_no) m->calm++; m->used = frame_no; m->head = head; return m; }
    m->calm = 0;
    if (!m->addr) {
        if (++meshes > MESHES * 3 / 4) full = 1;
        if (meshes >= MESHES - 1) { meshes--; return NULL; }
        m->addr = addr;
    } else {
        const int settled = m->seen == sum && m->used != frame_no;   /* the same twice, and no draw of this frame holds the old one */
        st.made_again++;
        m->seen = sum;
        if (!settled) {
            if (passings == sizeof now->passing / sizeof *now->passing) return NULL;
            m = &now->passing[passings++];
            memset(m, 0, sizeof *m);
            m->addr = addr;
            m->size = size;
            mesh_make(m, p, 1);
            return m;
        }
    }
    if (m->i || m->v || m->sv) scar_be_wait();                                         /* made again in its place: nobody may be drawing it */
    m->used = frame_no;
    m->size = size;
    m->sum = sum;
    m->head = head;
    mesh_make(m, p, 0);
    if (!m->in && !m->bad && m->sum != sum && passings < sizeof now->passing / sizeof *now->passing) {      /* no room: for this frame alone */
        m = &now->passing[passings++];
        memset(m, 0, sizeof *m);
        m->addr = addr;
        m->size = size;
        mesh_make(m, p, 1);
    }
    return m;
}

static const ScarMesh *mesh_get(uint32_t addr, uint32_t size)
{
    LOCK;
    const ScarMesh *m = mesh_find(addr, size);
    UNLOCK;
    return m;
}

/* ------------------------------------------------------------------ textures */
/* texture memory of 1 MB from the texture's own base; its DMA chain fills it as the GIF would */
BOTH(uint32_t *gsm, gsm);

static void put(uint32_t psm, uint32_t at, uint32_t v)
{
    if (psm == 0) { if (at < 0x40000) gsm[at] = v; }
    else if (psm == 0x13) { if (at < 0x100000) ((uint8_t *)gsm)[at] = (uint8_t)v; }
    else if (at < 0x200000) {
        uint8_t *b = (uint8_t *)gsm + (at >> 1);
        const int s = (at & 1) * 4;
        *b = (uint8_t)((*b & (0xF0 >> s)) | (v & 15) << s);
    }
}

/* the curve of crisp(). Between the same four points of the game lie times x times of ours: what those share is found once, and where the four are the same
   (most of a picture is empty or plain) so is all between them. Four colours at a time, no comparison waited for: a new weapon's picture held the game for a while */
typedef float Four __attribute__((vector_size(16), aligned(4)));
typedef int32_t FourI __attribute__((vector_size(16)));
static inline Four least_of(Four a, Four b) { const FourI m = a < b; return (Four)(((FourI)a & m) | ((FourI)b & ~m)); }
static inline Four most_of(Four a, Four b) { const FourI m = a > b; return (Four)(((FourI)a & m) | ((FourI)b & ~m)); }
static uint32_t coloured(Four s)
{
    uint32_t c = 0;
    for (int j = 0; j < 3; j++) { const float e = s[3] > 0.004f ? s[j] / s[3] : 0; c |= (uint32_t)(e > 255 ? 255 : e + 0.5f) << 8 * j; }
    return c | (uint32_t)(s[3] * 128 + 0.5f) << 24;
}
static void curved(const float (*in)[4], int w, int h, int times, uint32_t *out)       /* times: 2 or 4 */
{
    float part[4][4], much[4][4][4][4];                               /* how much of each of four points in a row; and of all sixteen */
    for (int i = 0; i < times; i++) {
        const float u = (i + 0.5f) / times;
        part[i][0] = ((-0.5f * u + 1) * u - 0.5f) * u; part[i][1] = (1.5f * u - 2.5f) * u * u + 1;
        part[i][2] = ((-1.5f * u + 2) * u + 0.5f) * u; part[i][3] = (0.5f * u - 0.5f) * u * u;
    }
    for (int k = 0; k < 256; k++) if (k >> 6 < times && (k >> 4 & 3) < times) much[k >> 6][k >> 4 & 3][k >> 2 & 3][k & 3] = part[k >> 4 & 3][k & 3] * part[k >> 6][k >> 2 & 3];
    for (int y0 = -1; y0 < h; y0++) for (int x0 = -1; x0 < w; x0++) {
        Four q[4][4];
        for (int b = 0; b < 4; b++) for (int a = 0; a < 4; a++) {
            const int x = x0 - 1 + a, y = y0 - 1 + b;
            q[b][a] = *(const Four *)(const void *)in[(y < 0 ? 0 : y >= h ? h - 1 : y) * w + (x < 0 ? 0 : x >= w ? w - 1 : x)];
        }
        const Four lo = least_of(least_of(q[1][1], q[1][2]), least_of(q[2][1], q[2][2])), hi = most_of(most_of(q[1][1], q[1][2]), most_of(q[2][1], q[2][2]));
        const Four middle = (lo + hi) / 2;
        const int plain_here = !memcmp(&lo, &hi, 16);
        const uint32_t all = plain_here ? coloured(lo) : 0;
        for (int j = 0; j < times; j++) for (int i = 0; i < times; i++) {
            const int X = x0 * times + times / 2 + i, Y = y0 * times + times / 2 + j;
            if (X < 0 || Y < 0 || X >= w * times || Y >= h * times) continue;
            if (plain_here) { out[Y * w * times + X] = all; continue; }
            Four s = {0, 0, 0, 0};
            for (int b = 0; b < 4; b++) for (int a = 0; a < 4; a++) s += much[j][i][b][a] * q[b][a];
            s = middle + (s - middle) * 2;
            out[Y * w * times + X] = coloured(least_of(most_of(s, lo), hi));
        }
    }
}

/* the small pictures of the meter, the map and the letters, times 2 or 4: a smooth curve through the game's points, then its edges drawn together
   (never past the points around). Few colours: they stay textures of 256 */
static int crisp(ScarTexture *t, uint32_t psm, uint32_t tbw, uint32_t pal_at, uint32_t w, uint32_t h, uint32_t times)
{
    float (*in)[4] = malloc(w * h * sizeof *in);
    uint32_t *out = malloc(w * h * times * times * 4);
    int ok = 0;
    if (!in || !out) goto over;
    for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) {
        const uint32_t at = scar_gs_addr(psm, 0, tbw, x, y), i = psm == 0x13 ? ((uint8_t *)gsm)[at & 0xFFFFF] : ((uint8_t *)gsm)[at >> 1 & 0xFFFFF] >> (at & 1) * 4 & 15;
        const uint32_t px = psm == 0x14 ? i & 7 : (i & 7) | (i & 16) >> 1, py = psm == 0x14 ? i >> 3 : (i >> 5) * 2 + (i >> 3 & 1), c = gsm[scar_gs_addr(0, pal_at, 1, px, py) & 0x3FFFF];
        const float a = (c >> 24) / 128.0f;
        for (int j = 0; j < 3; j++) in[y * w + x][j] = (c >> 8 * j & 255) * a;
        in[y * w + x][3] = a;
    }
    curved((const float (*)[4])in, (int)w, (int)h, (int)times, out);
    t->w = (uint16_t)(w * times); t->h = (uint16_t)(h * times); t->levels = 1;
    t->px = scar_be_alloc(1, (size_t)t->w * t->h);
    t->room = t->px ? (uint32_t)t->w * t->h : 0;
    t->pal = scar_be_alloc(1, 1024);
    if (!t->px || !t->pal) goto over;
    static const uint8_t keep[4] = {0, 2, 3, 4};                      /* bits given up until 256 colours are enough */
    for (int k = 0; k < 4 && !ok; k++) {
        static uint32_t key[1024];
        static int16_t slot[1024];
        uint32_t n = 0, pal[256] = {0};
        const uint32_t drop = (1u << keep[k]) - 1, all = ~(drop * 0x010101u | (uint32_t)(drop >> 1) << 24), half = k ? (drop + 1) / 2 * 0x010101u & 0x7F7F7F : 0;
        memset(slot, 255, sizeof slot);
        ok = 1;
        for (uint32_t i = 0; i < (uint32_t)t->w * t->h; i++) {
            const uint32_t c = out[i] & all;
            uint32_t at = c * 0x9E3779B1u >> 22;
            while (slot[at] >= 0 && key[at] != c) at = (at + 1) & 1023;
            if (slot[at] < 0) {
                if (n == 256) { ok = 0; break; }
                key[at] = c;
                uint32_t full_c = c;                                   /* the middle of what falls together; white and black stay */
                for (int j = 0; j < 3; j++) { const uint32_t e = c >> 8 * j & 255; if (e && e < (all & 255)) full_c += half & 0xFFu << 8 * j; else if (e) full_c |= 0xFFu << 8 * j; }
                if (c >> 24 >= (all >> 24 & 128)) full_c = (full_c & 0xFFFFFF) | 128u << 24;
                pal[n] = full_c;
                slot[at] = (int16_t)n++;
            }
            t->px[i] = (uint8_t)slot[at];
        }
        if (ok) memcpy(t->pal, pal, sizeof pal);
    }
over:
    if (!ok) texture_drop(t);
    free(in);
    free(out);
    return ok;
}

/* Where the GS keeps each pixel is the same in every page (8 KB): a table a format, made once from scar_gs_addr, and whole rows at a time. A texture of
   256 x 256 took two calls of it a pixel: while the city is loaded, tens of milliseconds a frame */
typedef struct { uint16_t w, h; uint32_t n; uint16_t *at; } Page;      /* n: pixels in a page */
static const Page *page_of(uint32_t psm)
{
    static Page page[3] = {{64, 32, 2048, NULL}, {128, 64, 8192, NULL}, {128, 128, 16384, NULL}};
    Page *g = &page[psm == 0 ? 0 : psm == 0x13 ? 1 : 2];
    if (!g->at) {
        uint16_t *a = malloc(g->n * sizeof *a);
        if (!a) return NULL;
        for (int y = 0; y < g->h; y++) for (int x = 0; x < g->w; x++) a[y * g->w + x] = (uint16_t)scar_gs_addr(psm, 0, g->w / 64, x, y);
        g->at = a;
    }
    return g;
}
/* a picture of rw x rh sent to the start of the texture memory, buffer width bw; 0: not this way */
static int page_in(uint32_t form, uint32_t bw, uint32_t rw, uint32_t rh, const uint8_t *s)
{
    if (form == 0x14) return 0;
    const Page *g = page_of(form);
    const uint32_t across = bw * 64 / (g ? g->w : 1);
    if (!g || !across || bw * 64 % g->w || rw > bw * 64 || across * ((rh + g->h - 1) / g->h) * 8192 > 1u << 20) return 0;
    for (uint32_t y = 0; y < rh; y++) {
        const uint16_t *row = g->at + y % g->h * g->w;
        for (uint32_t x = 0; x < rw; x += g->w) {
            const uint32_t n = rw - x < g->w ? rw - x : g->w;
            uint32_t *to = gsm + (y / g->h * across + x / g->w) * 2048;
            if (form == 0) for (uint32_t i = 0; i < n; i++) to[row[i]] = rd32(s + 4 * i);
            else for (uint32_t i = 0; i < n; i++) ((uint8_t *)to)[row[i]] = s[i];
            s += form == 0 ? 4 * n : n;
        }
    }
    return 1;
}
/* one row of w pixels from there */
static int page_row(uint32_t psm, uint32_t bw, uint32_t w, uint32_t y, uint8_t *out)
{
    const Page *g = page_of(psm);
    const uint32_t across = bw / 2;
    if (!g || !across || bw % 2 || w > bw * 64 || (y / g->h * across + (w - 1) / g->w + 1) * 8192 > 1u << 20) return 0;
    const uint16_t *row = g->at + y % g->h * g->w;
    for (uint32_t x = 0; x < w; x += g->w) {
        const uint32_t n = w - x < g->w ? w - x : g->w;
        const uint8_t *from = (const uint8_t *)(gsm + (y / g->h * across + x / g->w) * 2048);
        if (psm == 0x13) for (uint32_t i = 0; i < n; i++) out[x + i] = from[row[i]];
        else for (uint32_t i = 0; i < n; i++) out[x + i] = from[row[i] >> 1] >> (row[i] & 1) * 4 & 15;
    }
    return 1;
}
#ifdef SCAR_CHECK_TEX                                                  /* PC only: each pixel against the slow way */
static uint32_t tex_same, tex_other, tex_slow;
#endif

/* the sizes of a texture one behind the other, each half the one before, rows of 8 at least */
static uint32_t sizes_of(uint32_t w, uint32_t h, uint32_t *bytes)
{
    uint32_t n = 1;
    *bytes = w * h;
    if (w < 32 || h < 32) return 1;
    while (w > 8 && h > 8 && n < 6) { w /= 2; h /= 2; *bytes += w * h; n++; }
    return n;
}
/* the palette's entry nearest to a colour, the first of equals; alpha counts four times. pal: the four bytes of the entries, a row each */
static uint32_t nearest(const uint8_t pal[4][256], const uint32_t s[4])
{
#ifdef __ARM_NEON
    static const uint32_t lanes[4] = {0, 1, 2, 3};
    const uint8x8_t r = vdup_n_u8((uint8_t)s[0]), g = vdup_n_u8((uint8_t)s[1]), b = vdup_n_u8((uint8_t)s[2]), a = vdup_n_u8((uint8_t)s[3]);
    uint32x4_t best = vdupq_n_u32(~0u), at = vdupq_n_u32(0), here = vld1q_u32(lanes);
    for (int i = 0; i < 256; i += 8) {
        const uint8x8_t x = vabd_u8(vld1_u8(pal[0] + i), r), y = vabd_u8(vld1_u8(pal[1] + i), g), z = vabd_u8(vld1_u8(pal[2] + i), b), w = vabd_u8(vld1_u8(pal[3] + i), a);
        const uint16x8_t xx = vmull_u8(x, x), yy = vmull_u8(y, y), zz = vmull_u8(z, z), ww = vmull_u8(w, w);
        const uint32x4_t d[2] = {vaddq_u32(vaddl_u16(vget_low_u16(xx), vget_low_u16(yy)), vaddw_u16(vshll_n_u16(vget_low_u16(ww), 2), vget_low_u16(zz))),
                                 vaddq_u32(vaddl_u16(vget_high_u16(xx), vget_high_u16(yy)), vaddw_u16(vshll_n_u16(vget_high_u16(ww), 2), vget_high_u16(zz)))};
        for (int k = 0; k < 2; k++) {
            const uint32x4_t less = vcltq_u32(d[k], best);
            best = vbslq_u32(less, d[k], best);
            at = vbslq_u32(less, here, at);
            here = vaddq_u32(here, vdupq_n_u32(4));
        }
    }
    uint32_t d[4], n[4], k = 0;
    vst1q_u32(d, best); vst1q_u32(n, at);
    for (uint32_t i = 1; i < 4; i++) if (d[i] < d[k] || (d[i] == d[k] && n[i] < n[k])) k = i;
    return n[k];
#else
    uint32_t best = ~0u, at = 0;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t d = 0;
        for (int j = 0; j < 4; j++) { const int e = (int)pal[j][i] - (int)s[j]; d += (uint32_t)(e * e * (j == 3 ? 4 : 1)); }
        if (d < best) { best = d; at = i; }
    }
    return at;
#endif
}
void scar_draw_smaller(ScarTexture *t)
{
    static uint16_t near[1 << 15];                                    /* the palette's entry for a colour (4 bits each, alpha 3), + 1 */
    static uint32_t pal[256], part[1025];                             /* part: 2^28 / weight, rounded up: the Vita's processor has no division */
    static uint8_t rows[4][256];
    const uint8_t *from = t->px;
    uint8_t *to = t->px + t->w * t->h;
    uint32_t w = t->w, h = t->h;
    memcpy(pal, t->pal, sizeof pal);                                  /* (the GPU's memory is slow to read) */
    for (int i = 0; i < 256; i++) for (int j = 0; j < 4; j++) rows[j][i] = (uint8_t)(pal[i] >> 8 * j);
    memset(near, 0, sizeof near);
    uint32_t edges = 0;                                               /* blocks of four that only partly let through, of the first size */
    for (int l = 1; l < t->levels; l++, from = to, to += w * h) {
        if (l == 2) t->holes = edges > w * h / 16;
        const uint32_t was = w;
        w /= 2; h /= 2;
        for (uint32_t y = 0; y < h; y++) {
            const uint8_t *a = from + 2 * y * was, *b = a + was;
            for (uint32_t x = 0; x < w; x++) {
                const uint32_t c[4] = {pal[a[2 * x]], pal[a[2 * x + 1]], pal[b[2 * x]], pal[b[2 * x + 1]]};
                uint32_t s[4];
                if (!(((c[0] ^ c[1]) | (c[0] ^ c[2]) | (c[0] ^ c[3])) >> 24)) {      /* one alpha, as in nearly all: the plain middle is the same */
                    const uint32_t two = (c[0] & 0xFF00FF) + (c[1] & 0xFF00FF) + (c[2] & 0xFF00FF) + (c[3] & 0xFF00FF);
                    s[0] = two >> 2 & 255;
                    s[1] = ((c[0] >> 8 & 255) + (c[1] >> 8 & 255) + (c[2] >> 8 & 255) + (c[3] >> 8 & 255)) >> 2;
                    s[2] = two >> 18;
                    s[3] = c[0] >> 24;
                } else {
                    uint32_t weight = 0;
                    edges++;
                    s[0] = s[1] = s[2] = 0;
                    for (int k = 0; k < 4; k++) {
                        const uint32_t e = (c[k] >> 24) + 1;          /* what cannot be seen does not colour the edge */
                        weight += e;
                        for (int j = 0; j < 3; j++) s[j] += (c[k] >> 8 * j & 255) * e;
                    }
                    if (!part[weight]) part[weight] = ((1u << 28) + weight - 1) / weight;
                    for (int j = 0; j < 3; j++) s[j] = (uint32_t)((uint64_t)s[j] * part[weight] >> 28);      /* (s / weight, exactly: s is under 2^18, weight up to 2^10) */
                    s[3] = (weight - 4) / 4;
                }
                if (s[3] < 128) s[3] = s[3] * 5 / 4 > 128 ? 128 : s[3] * 5 / 4;      /* leaves and fences are cut by it: they must not vanish far away */
                const uint32_t key = s[0] >> 4 | s[1] >> 4 << 4 | s[2] >> 4 << 8 | (s[3] > 127 ? 7u : s[3] >> 5) << 12;
                if (!near[key]) near[key] = (uint16_t)(nearest((const uint8_t (*)[256])rows, s) + 1);
                to[y * w + x] = (uint8_t)(near[key] - 1);
            }
        }
    }
}

static void texture_make(ScarTexture *t, const uint8_t *o)
{
    const uint64_t tex0 = rd64(o + 0x28);
    const uint32_t tbw = tex0 >> 14 & 63, psm = tex0 >> 20 & 63, w = 1u << (tex0 >> 26 & 15), h = 1u << (tex0 >> 30 & 15);
    const uint32_t pal_at = ((uint32_t)(tex0 >> 37) & 0x3FFF) - (tex0 & 0x3FFF) + t->pal_off;
    uint32_t a = RAM(rd32(o + 0x90)), base = 0, sends = 0;
    uint64_t r[4] = {0};
    t->bad = 1;
    texture_drop(t);
    if ((psm != 0x13 && psm != 0x14) || (tex0 >> 51 & 15) || (tex0 >> 55 & 1) || w > 1024 || h > 1024) {
        if (st.odd_tex++ < 8) LOG("DRAW: the texture at %08x has TEX0 %016llx, not known here\n", (unsigned)t->addr, (unsigned long long)tex0);
        return;
    }
    if (!gsm && !(gsm = malloc(1u << 20))) hle_die(NULL, "no memory for the textures");
    for (int k = 0; k < 64 && a <= HLE_RAM_SIZE - 16; k++) {
        const uint32_t tag = gw(a), from = RAM(gw(a + 4)), n = (tag & 0xFFFF) * 16, id = tag >> 28 & 7;
        if (id == 1) {
            for (uint32_t q = a + 16; q < a + 16 + n && q <= HLE_RAM_SIZE - 16; q += 16) {
                const uint64_t reg = rd64(hle_ram + q + 8);
                if (reg >= 0x50 && reg <= 0x53) r[reg - 0x50] = rd64(hle_ram + q);
            }
            a += 16 + n;
            continue;
        }
        if (id != 3) break;
        const uint32_t bp = r[0] >> 32 & 0x3FFF, bw = r[0] >> 48 & 63, form = r[0] >> 56 & 63, rw = r[2] & 0xFFF, rh = r[2] >> 32 & 0xFFF;
        if (form > 0x14) { sends = 0; break; }
        const uint32_t bits = form == 0 ? 32 : form == 0x13 ? 8 : 4;
        if (!sends) base = bp;                                       /* the slot moves from frame to frame */
        a += 16;
        if (bp != base && bp != base + pal_at) continue;             /* a smaller level */
        if ((form && form != 0x13 && form != 0x14) || r[1] || r[3] || from > HLE_RAM_SIZE - rw * rh * bits / 8) { sends = 0; break; }
        sends++;
        const uint8_t *s = hle_ram + from;
        uint32_t i = 0;
#ifdef SCAR_CHECK_TEX
        if (bp == base && page_in(form, bw, rw, rh, s)) {
            int bad = 0;
            for (uint32_t y = 0; y < rh; y++) for (uint32_t x = 0; x < rw; x++, i++) {
                const uint32_t at = scar_gs_addr(form, 0, bw, x, y);
                bad |= form == 0 ? gsm[at] != rd32(s + 4 * i) : ((uint8_t *)gsm)[at] != s[i];
            }
            if (bad) tex_other++; else tex_same++;
            continue;
        } else if (bp == base) tex_slow++;
#else
        if (bp == base && page_in(form, bw, rw, rh, s)) continue;
#endif
        for (uint32_t y = 0; y < rh; y++)
            for (uint32_t x = 0; x < rw; x++, i++)
                put(form, scar_gs_addr(form, bp - base, bw, x, y), form == 0 ? rd32(s + 4 * i) : form == 0x13 ? s[i] : s[i >> 1] >> (i & 1) * 4);
    }
    if (sends < 2) {
        if (st.odd_tex++ < 8) LOG("DRAW: the texture at %08x is sent in a way not known here\n", (unsigned)t->addr);
        return;
    }
    const uint32_t times = scar_draw_hud && hud_on ? w <= 64 && h <= 64 && w >= 8 ? 4 : w <= 256 && h <= 256 && w >= 8 ? 2 : 1 : 1;
    if (times > 1 && crisp(t, psm, tbw, pal_at, w, h, times)) { t->bad = 0; scar_be_texture(t); st.made_tex++; return; }
    const uint32_t wide = w < 8 ? 8 : w;                              /* the GPU's rows are 8 wide at least: repeated */
    uint32_t bytes;
    t->w = wide; t->h = h;
    t->levels = (uint8_t)sizes_of(wide, h, &bytes);
    t->px = scar_be_alloc(1, bytes);
    t->room = t->px ? bytes : 0;
    t->pal = scar_be_alloc(1, 1024);
    if (!t->px || !t->pal) { texture_drop(t); no_room = no_texture = 1; t->sum = ~t->sum; return; }
    uint32_t pal[256] = {0};
    const uint32_t colours = psm == 0x14 ? 16 : 256;
    for (uint32_t i = 0; i < colours; i++) {
        const uint32_t x = colours == 16 ? i & 7 : (i & 7) | (i & 16) >> 1, y = colours == 16 ? i >> 3 : (i >> 5) * 2 + (i >> 3 & 1);
        pal[i] = gsm[scar_gs_addr(0, pal_at, 1, x, y) & 0x3FFFF];
    }
    memcpy(t->pal, pal, sizeof pal);
    static uint8_t row[1024];
    for (uint32_t y = 0; y < h; y++) {
        const int quick = w == wide && page_row(psm, tbw, w, y, row);
#ifdef SCAR_CHECK_TEX
        if (quick) {
            int bad = 0;
            for (uint32_t x = 0; x < w; x++) {
                const uint32_t at = scar_gs_addr(psm, 0, tbw, x, y);
                bad |= row[x] != (psm == 0x13 ? ((uint8_t *)gsm)[at & 0xFFFFF] : ((uint8_t *)gsm)[at >> 1 & 0xFFFFF] >> (at & 1) * 4 & 15);
            }
            if (bad) tex_other++; else tex_same++;
        } else tex_slow++;
        if (y == h - 1 && st.made_tex % 100 == 99) LOG("TEXCHECK: %u rows and pictures the same, %u different, %u the slow way\n", tex_same, tex_other, tex_slow);
#endif
        if (!quick) for (uint32_t x = 0; x < wide; x++) {
            const uint32_t at = scar_gs_addr(psm, 0, tbw, x & (w - 1), y);
            row[x] = psm == 0x13 ? ((uint8_t *)gsm)[at & 0xFFFFF] : ((uint8_t *)gsm)[at >> 1 & 0xFFFFF] >> (at & 1) * 4 & 15;
        }
        memcpy(t->px + y * wide, row, wide);
    }
    t->bad = 0;
    scar_be_texture(t);
    st.made_tex++;
}

static ScarTexture *texture_find(uint32_t shader, uint32_t *pal_at);

/* most materials keep their texture: looked at whole one frame in 16, else only the pointers on the way to it */
static struct { uint32_t shader, at, addr, data, frame, pal_at, pal; ScarTexture *t; } known[2048];
#define KNOWN_AT(shader) (((shader) >> 4) * 0x9E3779B1u >> 21)
static const ScarTexture *texture_get(uint32_t shader)
{
    shader = RAM(shader);
    if (shader < 0x100000 || shader > HLE_RAM_SIZE - 256) return NULL;
    const uint32_t k = KNOWN_AT(shader);
    if (known[k].shader == shader && known[k].t && frame_no - known[k].frame < 16 && gw(known[k].at) == known[k].addr &&
        gw(known[k].pal_at) == known[k].pal && gw(known[k].addr + 0x20) == known[k].data && known[k].t->addr == known[k].addr && !known[k].t->bad) { known[k].t->used = frame_no; return known[k].t; }
    known[k].shader = shader;
    known[k].pal_at = shader;
    LOCK;
    known[k].t = texture_find(shader, &known[k].pal_at);
    UNLOCK;
    known[k].pal = gw(known[k].pal_at);
    known[k].frame = frame_no;
    if (known[k].t) {
        known[k].addr = known[k].t->addr;
        known[k].data = gw(known[k].addr + 0x20);
        for (known[k].at = shader + 16; gw(known[k].at) != known[k].addr && known[k].at < shader + 96;) known[k].at += 4;
    }
    return known[k].t;
}

/* a texture may bring several palettes: the material's own TEX0 (the texture's, but for the places in video memory, which move) tells which.
   pal_at: where the material keeps it */
static uint32_t palette_of(uint32_t shader, const uint8_t *o, uint32_t *pal_at)
{
    const uint64_t own = rd64(o + 0x28), same = ~(0x3FFFull | 7ull << 34 | 0x3FFFull << 37 | 7ull << 61);
    for (uint32_t a = shader + 16; a < shader + 104; a += 4) {
        const uint64_t v = rd64(hle_ram + a);
        if ((v ^ own) & same) continue;
        const uint32_t off = ((uint32_t)(v >> 37) - (uint32_t)v - (uint32_t)(own >> 37) + (uint32_t)own) & 0x3FFF;
        *pal_at = a + 4;
        return off < 32 ? off : 0;
    }
    return 0;
}

static ScarTexture *texture_find(uint32_t shader, uint32_t *pal_at)
{
    uint32_t addr = 0;
    for (uint32_t o = 16; o < 96 && !addr; o += 4) {
        const uint32_t a = gw(shader + o);
        if (a > 0x100000 && a < HLE_RAM_SIZE - 256 && !(a & 3) && gw(a) == 0x7FDEE0) addr = a;
    }
    if (!addr) return NULL;
    const uint8_t *o = hle_ram + addr;
    const uint32_t off = palette_of(shader, o, pal_at);
    const uint32_t data = RAM(rd32(o + 0x20)), chain = RAM(rd32(o + 0x90));
    uint32_t sum = rd32(o + 0x0C) ^ rd32(o + 0x10) * 31 ^ rd32(o + 0x20) * 0x01000193u ^ rd32(o + 0x90) * 0x9E3779B1u;
    if (data < 0x4000 || data > HLE_RAM_SIZE - 1024 - 32 * 256 || chain < 0x4000 || chain > HLE_RAM_SIZE - 1024) return NULL;
    /* the palette (16 or 256 colours; the next ones follow it), then some of the pixels, which the first reference of its chain gives */
    const int few = (rd32(o + 0x28) >> 20 & 63) == 0x14;
    const uint32_t pal = data + off * (few ? 64 : 256);
    sum = sum_words(sum, hle_ram + pal, few ? 16 : 256);
    for (uint32_t a = chain, k = 0; k < 8 && a < HLE_RAM_SIZE - 16; k++) {
        const uint32_t tag = gw(a), n = (tag & 0xFFFF) * 16, id = tag >> 28 & 7;
        if (id == 1) { a += 16 + n; continue; }
        const uint32_t from = RAM(gw(a + 4));
        if (id == 3 && n && from <= HLE_RAM_SIZE - n) for (uint32_t j = 1; j <= 12; j++) sum = (sum ^ gw((j < 12 ? from + n / 12 * j : from + n - 16) & ~3u)) * 0x01000193u;
        break;
    }
    uint32_t k = (addr >> 4) * 0x9E3779B1u >> 21 & (TEXTURES - 1);
    uint32_t gone = TEXTURES;
    while (tex[k].addr && (tex[k].addr != addr || tex[k].pal_off != off)) { if (tex[k].addr == GONE && gone == TEXTURES) gone = k; k = (k + 1) & (TEXTURES - 1); }
    if (!tex[k].addr && gone != TEXTURES) { memset(&tex[k = gone], 0, sizeof tex[k]); textures--; }
    ScarTexture *t = &tex[k];
    if (!t->addr || t->sum != sum) {
        if (!t->addr) {
            if (++textures > TEXTURES * 3 / 4) full = 1;
            if (textures >= TEXTURES - 1) { textures--; return NULL; }
            t->addr = addr;
            t->pal_off = off;
        }
        else scar_be_wait();
        t->sum = sum;
        texture_make(t, o);
    }
    t->used = frame_no;
    return t->bad ? NULL : t;
}

/* When little of the back end's memory is left, what no draw asked for in a while gives its place to the rest. Driving brings new streets all the time:
   before, nothing was ever given back, so the memory filled up, everything new was missing from the picture for a frame (textures white) and then all
   was made again. The entry stays: asked for once more, it is made again */
#define ROOM_LEFT 15                   /* percent */
#define AT_ONCE (short_now ? 1500u : 200u)       /* things of a kind given up in one go: two pieces each, and the pool notes 4096. A few when there is time */
static uint32_t age_of(int video)      /* not asked for in so many frames: the less there is left, the sooner */
{
    const unsigned left = scar_be_room(video);
    return left >= ROOM_LEFT ? 0 : left >= 10 ? 600 : left >= 5 ? 240 : 90;
}
static void make_room(void)
{
    static uint32_t looked, short_for;
    const int short_now = no_room;
    no_room = 0;
    if (short_now) { st.tight++; short_for++; } else short_for = 0;
    if (short_for > 60) { full = 1; short_for = 0; return; }          /* many small holes, or too much in one picture: once from the start */
    if (frame_no - looked < 8) return;
    const uint32_t age[2] = {short_now ? 8 : age_of(0), short_now ? 8 : age_of(1)};       /* (8: more than the lists that are still being drawn) */
    if (!age[0] && !age[1]) return;
    looked = frame_no;
    scar_be_wait();                                                   /* the other core may be making smaller sizes of one of them */
    for (uint32_t k = 0, n = 0; age[0] && k < MESHES && n < AT_ONCE; k++) {
        ScarMesh *m = &mesh[k];
        if (!m->addr || !m->room[0] || frame_no - m->used <= age[0]) continue;
        mesh_drop(m);
        m->in = m->calm = 0; m->seen = m->sum; m->sum = ~m->sum; m->head = ~m->head;
        st.dropped++; n++;
    }
    for (uint32_t k = 0, n = 0; age[1] && k < TEXTURES && n < AT_ONCE; k++) {
        ScarTexture *t = &tex[k];
        if (!t->addr || !t->room || frame_no - t->used <= age[1]) continue;
        texture_drop(t);
        t->bad = 1; t->sum = ~t->sum;
        st.dropped++; n++;
    }
}

/* The entries themselves: a long drive brings more meshes and textures than the tables hold. When three quarters were taken everything used to start again,
   and all that is in the picture was made anew in one frame: 0.8 s with nothing moving, on a Vita. Now, from the half on, a few places are looked at each
   frame and what no draw asked for in a long while is forgotten: 20 s, and 4 s when it gets tight */
#define LOOKED 256                     /* places a frame: once around the meshes in a second */
static uint32_t old_of(uint32_t taken, uint32_t places) { return taken <= places / 2 ? 0 : taken <= places * 5 / 8 ? 600 : 120; }
static void forget(void)
{
    static uint32_t at[2];
    const uint32_t old[2] = {old_of(meshes, MESHES), old_of(textures, TEXTURES)};
    if (!old[0] && !old[1]) return;
    LOCK;
    /* downwards: behind a place that is free nobody looks on, so a forgotten one before it is free as well */
    for (uint32_t n = 0; old[0] && n < LOOKED; n++) {
        const uint32_t k = --at[0] & (MESHES - 1);
        ScarMesh *m = &mesh[k];
        if (!m->addr || (m->addr != GONE && frame_no - m->used <= old[0])) continue;
        if (m->addr != GONE) { mesh_drop(m); memset(m, 0, sizeof *m); m->addr = GONE; st.forgotten++; }
        if (!mesh[(k + 1) & (MESHES - 1)].addr) { m->addr = 0; meshes--; }
    }
    for (uint32_t n = 0; old[1] && n < LOOKED / 4; n++) {
        const uint32_t k = --at[1] & (TEXTURES - 1);
        ScarTexture *t = &tex[k];
        if (!t->addr || (t->addr != GONE && frame_no - t->used <= old[1])) continue;
        if (t->addr != GONE) { texture_drop(t); memset(t, 0, sizeof *t); t->addr = GONE; st.forgotten++; }
        if (!tex[(k + 1) & (TEXTURES - 1)].addr) { t->addr = 0; textures--; }
    }
    UNLOCK;
}

/* ------------------------------------------------------------------ the frame's list */

static float copy_shade[COPIES];     /* how bright each stands: where the third row has its w. The PS2 multiplies the colours of unlit ones by it (VU1 program at 0x342, 0x5aa) */
void scar_draw_copies(const uint8_t *const *p, uint32_t n)
{
    copies = 0;
    for (uint32_t k = 0; k < n && copies < COPIES; k++, copies++)
        for (int i = 0; i < 4; i++) {
            for (int j = 0; j < 3; j++) memcpy(&copy[copies][i][j], p[k] + 32 * i + 8 * j, 4);
            copy[copies][i][3] = i == 3;
            if (i == 2) memcpy(&copy_shade[copies], p[k] + 88, 4);
        }
}

static const uint8_t *constants(uint32_t ctx)                         /* what the context sends to VU1 ahead of a draw */
{
    const uint32_t a = gw(ctx + 928);
    if (a >> 28 == 7) return (a & 0x3FFF) > 0x4000 - 0x1E0 ? NULL : hle_spr + (a & 0x3FFF);
    return RAM(a) > HLE_RAM_SIZE - 0x1E0 ? NULL : hle_ram + RAM(a);
}

static void sky_takes(void)                                           /* the last draw is not of the picture */
{
    ScarItem *t = item_nth(--items);
    t->scissored = 0;                                                 /* (the game's is that picture's edge) */
    if (skies < SCAR_SKY_ITEMS) now->sky[skies++] = *t;
}
static void clip_of(float o[4][4], const uint8_t *c)                  /* the game's: screen = middle + port * x / w, y down, depth 0 near .. -w far.
   The middle is 2048, 2048 but for the map in its corner */
{
    float port[2], mid[2];
    memcpy(o, c + 0x80, 64);
    memcpy(port, c + 0x110, 8);
    memcpy(mid, c + 0x120, 8);
    for (int j = 0; j < 2; j++) mid[j] = mid[j] > 0 && mid[j] < 4096 ? mid[j] - 2048 : 0;
    for (int i = 0; i < 4; i++) {
        o[i][0] = (o[i][0] * port[0] + o[i][3] * mid[0]) / 320;
        o[i][1] = -(o[i][1] * port[1] + o[i][3] * mid[1]) / 224;
        o[i][2] = -o[i][2];
        if (scar_draw_wide && !in_sky()) o[i][0] *= 4 / 3.0f;                    /* the game's own widescreen: its picture is ours, squeezed (the sky the sea mirrors is not). All here counts in halves of the 4:3 one */
    }
}
/* nearly all draws of a frame share one: kept once. NULL: no place left */
/* (the Vita's memcmp() goes a byte at a time) */
static int alike(const void *a, const void *b, uint32_t words)
{
    const uint32_t *p = a, *q = b;
    uint32_t d = 0;
    for (uint32_t k = 0; k < words && !d; k++) d = p[k] ^ q[k];
    return !d;
}
static const float (*clip_get(const uint8_t *c))[4]
{
    if (clips && alike(clip_from, c + 0x80, 16) && alike(clip_from + 64, c + 0x110, 2) && alike(clip_from + 72, c + 0x120, 2)) return (const float (*)[4])now->clip[clips - 1];
    if (clips == CLIPS) return NULL;
    memcpy(clip_from, c + 0x80, 64);
    memcpy(clip_from + 64, c + 0x110, 8);
    memcpy(clip_from + 72, c + 0x120, 8);
    clip_of(now->clip[clips], c);
    return (const float (*)[4])now->clip[clips++];
}

/* ------------------------------------------------------------------ loose primitives */
#define LOOSE_BOXES 7
#define LOOSE_BOARDS 5
#define LOOSE_POINTS 6
static ScarItem loose;
static void tint_of(ScarItem *t, uint32_t shader);
static uint32_t loose_kind;
static int loose_ok;
static float loose_light[8][4];
static int loose_person;
static uint32_t odd_kind[16];          /* loose pieces not known here, by kind */

void scar_draw_begin(uint32_t ctx, uint32_t shader, uint32_t kind)
{
    if (!scar_draw_on) return;
    TIME_IN;
    ctx = RAM(ctx);
    const uint8_t *c = constants(ctx);
    if (volumes | volume_n | volume_on) shade_people();
    if ((loose_ok = c != NULL && visible())) {
        memset(&loose, 0, sizeof loose);
        loose.fade[0] = loose.fade[1] = loose.tint[0] = loose.tint[1] = loose.tint[2] = 1;
        memcpy(loose.cam, c + 0x40, 64);
        {                                                             /* the program at 0x560 multiplies by the material's colour (the meter's red); 0x342 does not */
            const uint32_t s = RAM(shader ? shader : gw(ctx + 1044)), a = RAM(gw(s + 24));
            if (gw(s) == 0x7FD3B0 && a > 0x100000 && a < HLE_RAM_SIZE - 16 && gw(a + 12) == 0x560) {
                if (kind != LOOSE_BOARDS && kind != LOOSE_POINTS) tint_of(&loose, s);       /* (smoke, fire and halos have it in their points already: points, boards) */
                if (r_clear >= 0 && r_clear < 1) loose.fade[0] = loose.fade[1] = scar_draw_hud && hud_on ? sqrtf(r_clear) : r_clear;      /* the meter a little fuller than the PS2's: easier to read */
            }
        }
        loose.clip = clip_get(c);
        if (!loose.clip) { loose_ok = 0; st.lost++; TIME_OUT; return; }
        look(&loose, NULL);
        memcpy(loose_light[0], c + 0x140, 3 * 16);
        memcpy(loose_light[3], c + 0x170, 5 * 16);
        loose_light[3][3] = 1;
        loose_person = gw(RAM(shader ? shader : gw(ctx + 1044))) == 0x8017C0;      /* pieces of people that the game puts together point by point: a collar, a part of a head */
        if (loose_person) { const uint32_t k = gw(0x8084AC); memcpy(&loose_light[3][3], &k, 4); }
        loose_kind = kind;
        no_texture = 0;
        loose.tex = texture_get(shader ? shader : gw(ctx + 1044));
        if (no_texture) { loose_ok = 0; st.lost++; }
    }
    TIME_OUT;
}

typedef struct { float uv[2], x[3], nrm[3]; uint8_t c[4]; } LooseVertex;

/* a square in the camera's space: centre, half sides, colour (128 = 1), u and v of its corners (-x -y, +x -y, -x +y, +x +y) */
static void square(LooseVertex *v, const float *c, const float *x, const float *y, const uint8_t *colour, const float uv[4][2])
{
#ifdef __ARM_NEON
    /* (the fourth lane falls on the normal, which squares do not have) */
    const float32x4_t C = {c[0], c[1], c[2], 0}, X = {x[0], x[1], x[2], 0}, Y = {y[0], y[1], y[2], 0}, l = vsubq_f32(C, X), r = vaddq_f32(C, X);
    const float32x4_t at[4] = {vsubq_f32(l, Y), vsubq_f32(r, Y), vaddq_f32(l, Y), vaddq_f32(r, Y)};
    if (scar_draw_quick) {
        for (int e = 0; e < 4; e++) {
            vst1q_f32(v[e].x, at[e]);
            memcpy(v[e].uv, uv[e], 8);
            memcpy(v[e].c, colour, 4);
        }
        return;
    }
#endif
    for (int e = 0; e < 4; e++) {
        for (int j = 0; j < 3; j++) v[e].x[j] = c[j] + (e & 1 ? x[j] : -x[j]) + (e & 2 ? y[j] : -y[j]);
        memcpy(v[e].uv, uv[e], 8);
        memcpy(v[e].c, colour, 4);
    }
}

static uint8_t tinted(uint32_t c, float by)
{
    const float v = (c & 255) * by;
    return v > 255 ? 255 : v < 0 ? 0 : (uint8_t)v;
}

/* fire, smoke, blood: 4 rows (object to camera), then two for each point: distance to a corner, turn, u0, u1; x y z and alpha.
   red, green and blue are the low bytes of x, y and z. As VU1 does: one near the camera for its size fades away, one with a corner more than 1024 pixels
   from the middle of the picture is left out */
static uint32_t points(const uint8_t *q, uint32_t n, LooseVertex *a)
{
    float m[4][4];
    uint32_t made = 0;
    memcpy(m, q, 64);
    for (uint32_t k = 2; k < n; k++) {
        const uint8_t *s = q + 32 * k;
        float h[4], c[3], x[3] = {0, 0, 0}, y[3] = {0, 0, 0}, pos[3];
        memcpy(h, s, 16);
        memcpy(pos, s + 16, 12);
        uint8_t colour[4] = {tinted(s[16], r_colour[0]), tinted(s[20], r_colour[1]), tinted(s[24], r_colour[2]), s[28] / 2};
        for (int j = 0; j < 3; j++) c[j] = pos[0] * m[0][j] + pos[1] * m[1][j] + pos[2] * m[2][j] + m[3][j];
        const float far = c[2] * loose.clip[2][3] + loose.clip[3][3], left = 2 - h[0] * h[0] / far;
        if (!(far > 0) || !(left > 0)) continue;
        if (left < 1) colour[3] = (uint8_t)(colour[3] * left);
        if (!colour[3]) continue;
        const float side = h[0] * 0.70710678f, co = cosf(h[1]) * side, si = sinf(h[1]) * side;
        x[0] = co; x[1] = si; y[0] = -si; y[1] = co;
        const float wide = fabsf(co) + fabsf(si), edge = far * 1024;
        if ((fabsf(c[0]) + wide) * fabsf(loose.clip[0][0]) * 320 > edge || (fabsf(c[1]) + wide) * fabsf(loose.clip[1][1]) * 224 > edge) continue;
        const float uv[4][2] = {{h[2], 0}, {h[3], 0}, {h[2], 1}, {h[3], 1}};
        square(a + 4 * made++, c, x, y, colour, uv);
    }
    return made;
}

/* glows and flames that turn to the camera: 18 rows for all (object to world, world to camera), then 18 each: colour, 4 rows of matrix, half width and
   height and how much nearer, how it turns (addresses in VU1's program), u v of the corners in turn */
static uint32_t boards(const uint8_t *q, uint32_t n, LooseVertex *a)
{
    float world[4][4], view[4][4], all[4][4];
    uint32_t made = 0;
    memcpy(world, q, 64);
    memcpy(view, q + 64, 64);
    mul(all, (const float(*)[4])world, (const float(*)[4])view);
    for (uint32_t k = 1; k < n; k++) {
        const uint8_t *s = q + 288 * k;
        float own[4][4], t[4][4], size[2], near_by, uvs[4][2], x[3] = {1, 0, 0}, y[3] = {0, 1, 0};
        const uint8_t colour[4] = {tinted(s[0], r_colour[0]), tinted(s[4], r_colour[1]), tinted(s[8], r_colour[2]), s[12] / 2};
        const uint32_t turn = rd32(s + 96);
        if (!colour[3]) continue;
        memcpy(own, s + 16, 64);
        memcpy(size, s + 80, 8);
        memcpy(&near_by, s + 88, 4);
        memcpy(uvs, s + 112, 32);
        mul(t, (const float(*)[4])own, (const float(*)[4])all);
        const float *c = t[3];
        if (turn == 0x41F || turn == 0x492) {                         /* about its own upright, facing the camera */
            const float *v = t[1], l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (!(l > 1e-6f)) continue;
            for (int j = 0; j < 3; j++) y[j] = v[j] / l;
            x[0] = y[1] * c[2] - y[2] * c[1]; x[1] = y[2] * c[0] - y[0] * c[2]; x[2] = y[0] * c[1] - y[1] * c[0];
            float w = sqrtf(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
            if (!(w > 1e-6f)) continue;
            if (turn == 0x492 && x[0] * t[0][0] + x[1] * t[0][1] + x[2] * t[0][2] < 0) w = -w;
            for (int j = 0; j < 3; j++) x[j] /= w;
        } else if (turn == 0x3F3) {                                   /* does not turn: the object's own sides */
            const float l = sqrtf(t[0][0] * t[0][0] + t[0][1] * t[0][1] + t[0][2] * t[0][2]), v = sqrtf(t[1][0] * t[1][0] + t[1][1] * t[1][1] + t[1][2] * t[1][2]);
            if (!(l > 1e-6f) || !(v > 1e-6f)) continue;
            for (int j = 0; j < 3; j++) { x[j] = t[0][j] / l; y[j] = t[1][j] / v; }
        } else if (turn == 0x447) {                                   /* about its own level side, facing the camera */
            const float *v = t[0], l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (!(l > 1e-6f)) continue;
            for (int j = 0; j < 3; j++) x[j] = v[j] / l;
            y[0] = c[1] * x[2] - c[2] * x[1]; y[1] = c[2] * x[0] - c[0] * x[2]; y[2] = c[0] * x[1] - c[1] * x[0];
            float w = sqrtf(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]);
            if (!(w > 1e-6f)) continue;
            if (y[0] * t[1][0] + y[1] * t[1][1] + y[2] * t[1][2] < 0) w = -w;
            for (int j = 0; j < 3; j++) y[j] /= w;
        } else if (turn != 0x3D3 && st.odd_board++ < 8) LOG("DRAW: a board turns in a way not known here (%x, blank %llu): drawn facing the screen\n", (unsigned)turn, (unsigned long long)hle_frame);
        float near[3] = {c[0], c[1], c[2]};
        for (int j = 0; j < 3; j++) { x[j] *= size[0]; y[j] *= size[1]; }
        /* a lamp's halo lies in front of the lamp it is the middle of: the third size says how much nearer (VU1 program at 0x3d3). Those that turn about a
           side of their own stay where they are: the light of Tony's office lamps lies behind their posts (compared with the PS2's title screen) */
        if (turn == 0x3D3) {
            const float far = sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]), by = near_by / far;
            if (far > 1e-6f) for (int j = 0; j < 3; j++) near[j] -= near[j] * by;
        }
        const float uv[4][2] = {{uvs[0][0], uvs[0][1]}, {uvs[1][0], uvs[1][1]}, {uvs[3][0], uvs[3][1]}, {uvs[2][0], uvs[2][1]}};
        square(a + 4 * made++, near, x, y, colour, uv);
    }
    return made;
}

/* One piece holds the letters of many places of the screen, and one line may come in several pieces. The runs of letters are kept until the frame is over;
   then those that touch, whatever piece they came in, are put together, and only a whole line goes to a side: one that reaches the middle stays */
typedef struct { ScarVertex *v; uint32_t from, n; float left, right, low, top, way[2]; } Run;   /* n letters from the from-th; way: the mesh's
   own units, along its x and its y, for one of ours to the right: Tony's arrow in the map is turned */
#define RUNS 512
static Run run[RUNS];
static uint32_t runs;
/* returns how much room the mesh must have for them to move, in its own units */
static float runs_of(const LooseVertex *a, uint32_t n)
{
    if (!scar_draw_hud || !hud_on || !hud_shown) return 0;
    float m[4][4], room = 0;
    const uint32_t first = runs;
    mul(m, (const float (*)[4])loose.cam, loose.clip);
    const float det = m[0][0] * m[1][1] - m[1][0] * m[0][1];
    if (!(fabsf(det) > 1e-12f)) return 0;
    Run now_run;
    memset(&now_run, 0, sizeof now_run);
    for (uint32_t k = 0; k <= n; k++) {
        Run b = {NULL, k, 1, 1e9f, -1e9f, 1e9f, -1e9f, {0, 0}};
        for (int e = 0; k < n && e < 4; e++) {
            const float *q = a[4 * k + e].x;
            float c[4];
            for (int j = 0; j < 4; j++) c[j] = q[0] * m[0][j] + q[1] * m[1][j] + q[2] * m[2][j] + m[3][j];
            if (!(c[3] > 0.01f)) { runs = first; return 0; }
            const float x = c[0] / c[3], y = c[1] / c[3];
            if (x < b.left) b.left = x;
            if (x > b.right) b.right = x;
            if (y < b.low) b.low = y;
            if (y > b.top) b.top = y;
            b.way[0] = c[3] * m[1][1] / det;
            b.way[1] = -c[3] * m[0][1] / det;
        }
        Run *w = &now_run;
        if (k < n && w->n && b.low < w->top && b.top > w->low && b.left - w->right < 0.05f && b.right > w->left - 0.05f) {
            w->n++;
            if (b.left < w->left) w->left = b.left;
            if (b.right > w->right) w->right = b.right;
            if (b.low < w->low) w->low = b.low;
            if (b.top > w->top) w->top = b.top;
            continue;
        }
        if (w->n && w->top <= 0) {                                    /* (hud_side moves nothing higher than -0.3; a line above that may still hold the next one, one_block) */
            if (runs == RUNS) { runs = first; return 0; }
            if (w->top <= -0.3f) for (int j = 0; j < 2; j++) if (fabsf(w->way[j]) / 3 > room) room = fabsf(w->way[j]) / 3;
            run[runs++] = *w;
        }
        *w = b;
    }
    return room;
}
static int one_line(const Run *a, const Run *b)
{
    const float low = a->low > b->low ? a->low : b->low, top = a->top < b->top ? a->top : b->top, ha = a->top - a->low, hb = b->top - b->low;
    /* the pieces of a line follow one another. What lies over another (a message comes over the count of the bullets) is something else */
    if (a->left < b->right - 0.03f && b->left < a->right - 0.03f) return 0;
    return top - low > 0.5f * (ha < hb ? ha : hb) && a->left - b->right < 0.04f && b->left - a->right < 0.04f;
}
/* a text of several lines stays together: "The Road To Sosa" ends in a short line that would go to the side alone */
static int one_block(const Run *a, const Run *b)
{
    const float ha = a->top - a->low, hb = b->top - b->low, gap = a->low > b->low ? a->low - b->top : b->low - a->top;
    return (fabsf(a->left - b->left) < 0.02f || fabsf(a->right - b->right) < 0.02f) && ha < 1.5f * hb && hb < 1.5f * ha && fabsf(gap) < 0.8f * ha;
}
static void lines_aside(void)
{
    static uint16_t line[RUNS];
    static Run box[RUNS];                                             /* of the whole line, then of the whole text */
    for (uint32_t k = 0; k < runs; k++) { line[k] = (uint16_t)k; box[k] = run[k]; }
    for (int text = 0; text < 2; text++) {
        for (uint32_t k = 0; k < runs; k++)
            for (uint32_t j = 0; j < k; j++) if (line[j] != line[k] && (text ? one_block : one_line)(&box[j], &box[k])) {
                const uint16_t old = line[k], new = line[j];
                for (uint32_t i = 0; i < (text ? runs : k + 1); i++) if (line[i] == old) line[i] = new;
            }
        for (uint32_t k = 0; k < runs; k++) {
            box[k] = run[k];
            for (uint32_t j = 0; j < runs; j++) if (line[j] == line[k]) {
                if (run[j].left < box[k].left) box[k].left = run[j].left;
                if (run[j].right > box[k].right) box[k].right = run[j].right;
                if (run[j].low < box[k].low) box[k].low = run[j].low;
                if (run[j].top > box[k].top) box[k].top = run[j].top;
            }
        }
    }
    for (uint32_t k = 0; k < runs; k++) {
        const float by = hud_side(box[k].left, box[k].right, box[k].top);
        if (by != 0 && run[k].v) for (uint32_t e = 0; e < 4 * run[k].n; e++)
            for (int j = 0; j < 2; j++) run[k].v[4 * run[k].from + e].p[j] += (int16_t)(by * run[k].way[j]);
    }
    runs = 0;
}

/* Sheets of one colour without a texture come together in one piece, whatever they belong to: the ground of the map, the marks of the magazines, the lines of a menu.
   When the piece goes to a side as a whole it is moved with its matrix, as everything else; else each sheet, with those that touch it, goes where it alone would. (With
   the phone's menu open its five sheets, not even seen, held the map's ground in the middle: a dark blue square beside a map that showed the street) */
static void sheets_aside(LooseVertex *a, uint32_t n)
{
    enum { MOST = 85 / 6 };
    if (!scar_draw_hud || !hud_on || !hud_shown || n % 6 || n < 12) return;
    float m[4][4], way[MOST][2];
    Run b[MOST], all = {NULL, 0, 0, 1e9f, -1e9f, 1e9f, -1e9f, {0, 0}};
    uint8_t of[MOST];
    const uint32_t sheets = n / 6;
    mul(m, (const float (*)[4])loose.cam, loose.clip);
    const float det = m[0][0] * m[1][1] - m[1][0] * m[0][1];
    if (!(fabsf(det) > 1e-12f)) return;
    for (uint32_t k = 0; k < sheets; k++) {
        b[k] = (Run){NULL, 0, 0, 1e9f, -1e9f, 1e9f, -1e9f, {0, 0}};
        of[k] = (uint8_t)k;
        for (uint32_t e = 6 * k; e < 6 * k + 6; e++) {
            const float *q = a[e].x;
            float c[4];
            for (int j = 0; j < 4; j++) c[j] = q[0] * m[0][j] + q[1] * m[1][j] + q[2] * m[2][j] + m[3][j];
            if (!(c[3] > 0.01f)) return;
            const float x = c[0] / c[3], y = c[1] / c[3];
            if (x < b[k].left) b[k].left = x;
            if (x > b[k].right) b[k].right = x;
            if (y < b[k].low) b[k].low = y;
            if (y > b[k].top) b[k].top = y;
            if (a[e].c[3]) b[k].n = 1;                                /* it is seen */
            way[k][0] = c[3] * m[1][1] / det;
            way[k][1] = -c[3] * m[0][1] / det;
        }
        if (b[k].left < all.left) all.left = b[k].left;
        if (b[k].right > all.right) all.right = b[k].right;
        if (b[k].top > all.top) all.top = b[k].top;
    }
    if (hud_side(all.left, all.right, all.top) != 0) return;
    for (uint32_t k = 0; k < sheets; k++)
        for (uint32_t i = 0; i < k; i++) if (of[i] != of[k] && b[i].n && b[k].n && b[i].left < b[k].right + 0.02f && b[k].left < b[i].right + 0.02f && b[i].low < b[k].top + 0.02f && b[k].low < b[i].top + 0.02f) {
            const uint8_t old = of[k];
            for (uint32_t e = 0; e <= k; e++) if (of[e] == old) of[e] = of[i];
        }
    for (uint32_t k = 0; k < sheets; k++) {
        float left = b[k].left, right = b[k].right, top = b[k].top;
        for (uint32_t i = 0; i < sheets; i++) if (of[i] == of[k]) {
            if (b[i].left < left) left = b[i].left;
            if (b[i].right > right) right = b[i].right;
            if (b[i].top > top) top = b[i].top;
        }
        const float by = b[k].n ? hud_side(left, right, top) : 0;
        if (by != 0) for (uint32_t e = 6 * k; e < 6 * k + 6; e++) for (int j = 0; j < 2; j++) a[e].x[j] += by * way[k][j];
    }
}

/* how far the points reach, and the largest of their u and v. A comparison of two floats makes the Vita's CPU wait for the answer; NEON's least and greatest do not */
static void loose_box(const LooseVertex *a, uint32_t vn, float lo[4], float hi[4], float *uv)
{
#ifdef __ARM_NEON
    if (scar_draw_quick) {
        float32x4_t l = vld1q_f32(a[0].x), h = l;
        float32x2_t u = vdup_n_f32(*uv);
        for (uint32_t k = 0; k < vn; k++) {
            const float32x4_t x = vld1q_f32(a[k].x);
            l = vminq_f32(l, x);
            h = vmaxq_f32(h, x);
            u = vmax_f32(u, vabs_f32(vld1_f32(a[k].uv)));
        }
        vst1q_f32(lo, l);
        vst1q_f32(hi, h);
        *uv = vget_lane_f32(vpmax_f32(u, u), 0);
        return;
    }
#endif
    for (uint32_t k = 0; k < vn; k++) {
        for (int j = 0; j < 3; j++) {
            const float v = a[k].x[j];
            if (!k || v < lo[j]) lo[j] = v;
            if (!k || v > hi[j]) hi[j] = v;
        }
        for (int j = 0; j < 2; j++) {
            const float t = a[k].uv[j] < 0 ? -a[k].uv[j] : a[k].uv[j];
            if (!(t <= *uv)) *uv = t;
        }
    }
}

void scar_draw_loose(const uint8_t *p, uint32_t bytes)
{
    if (!loose_ok && !volume_on) return;
    uint32_t n = 0, prim = 0;
    const uint8_t *row = NULL;
    uint32_t placed = 0;                                              /* squares already in the camera's space */
    const int per = loose_kind == LOOSE_BOARDS ? 18 : loose_kind == LOOSE_POINTS ? 2 : 3;
    for (uint32_t o = 8; o + 4 <= bytes;) {                           /* 8: after the DMA tag */
        const uint32_t w = rd32(p + o), cmd = w >> 24 & 0x7F, imm = w & 0xFFFF, num = w >> 16 & 255 ? w >> 16 & 255 : 256;
        uint32_t size = cmd == 0x20 ? 4 : cmd == 0x30 || cmd == 0x31 ? 16 : 0;
        o += 4;
        if (cmd >= 0x60) {
            if ((cmd & 15) != 0xC) break;
            size = 16 * num;
            if (size > bytes - o) break;
            if (num == 4 && !(imm & 0x3FF)) { n = rd32(p + o) & 255; prim = rd64(p + o + 48) >> 47 & 7; }
            else if ((imm & 0x3FF) == 4) {
                if (num == n) {                                       /* positions alone: shadow volumes */
                    if (volume_on && prim == 3) volume_take((const float (*)[4])(const void *)(p + o), n);
                    return;
                }
                if (num == per * n) row = p + o;
            }
        }
        o += size;
    }
    /* three rows of four words a vertex: s t, colour, x y z; or a box: colour, u0 v0 u1 v1, x y width height (y up, v up): letters, icons */
    if (volume_on) return;
    const int boxes = loose_kind == LOOSE_BOXES || per != 3;
    if (!row || !n || n > 85 || (!boxes && (n < 3 || prim < 3 || prim > 5))) {
        if (n && (st.odd_loose++, !odd_kind[loose_kind & 15]++)) LOG("DRAW: loose primitives %u, GS kind %u, %u vertices, in a form not known here\n", (unsigned)loose_kind, (unsigned)prim, (unsigned)n);
        return;
    }
    static LooseVertex a[4 * 85];
    if (per != 3) {
        n = placed = per == 2 ? points(row, n, a) : boards(row, n, a);
        if (!n) return;
    }
    const uint32_t vn = boxes ? 4 * n : n;
    /* a face the game moves on its CPU: normals (floats) in the place of the colours (whole numbers up to 255), lit as a mesh */
    int lit = 0;
    for (uint32_t k = 0; !boxes && !lit && k < n; k++) for (int j = 0; j < 3; j++) if (rd32(row + 48 * k + 16 + 4 * j) > 0xFFFF) lit = 1;
    if (lit && lights == LIGHTS) { st.lost++; return; }
    for (uint32_t k = 0; k < n && !placed; k++) {
        const uint8_t *q = row + 48 * k;
        if (!boxes) {
            memcpy(a[k].uv, q, 8);
            memcpy(a[k].x, q + 32, 12);
            if (lit) { memcpy(a[k].nrm, q + 16, 12); continue; }
            for (int j = 0; j < 4; j++) a[k].c[j] = q[16 + 4 * j];
            continue;
        }
        float t[4], b[4];
        memcpy(t, q + 16, 16);
        memcpy(b, q + 32, 16);
        for (int e = 0; e < 4; e++) {
            LooseVertex *v = &a[4 * k + e];
            v->uv[0] = t[e & 1 ? 2 : 0];
            v->uv[1] = t[e & 2 ? 3 : 1];
            v->x[0] = b[0] + (e & 1 ? b[2] : 0);
            v->x[1] = b[1] + (e & 2 ? b[3] : 0);
            v->x[2] = 0;
            for (int j = 0; j < 4; j++) v->c[j] = q[4 * j];
        }
    }
    if (!loose.on_top) wipe();                                        /* (it takes one of passing for itself) */
    if (passings == sizeof now->passing / sizeof *now->passing || items == ITEMS) { st.lost++; return; }
    if (!boxes && !lit && !loose.tex && prim == 3) sheets_aside(a, n);
    const uint32_t runs_before = runs;
    const float room = boxes && !placed ? runs_of(a, n) : 0;
    float lo[4], hi[4], uv = 1e-6f, half = 1e-6f;
    if (!loose.tex) for (uint32_t k = 0; k < vn; k++) a[k].uv[0] = a[k].uv[1] = 0;            /* no texture: the game does not write them */
    loose_box(a, vn, lo, hi, &uv);
    for (int j = 0; j < 2; j++) { lo[j] -= room; hi[j] += room; }
    ScarMesh *m = &now->passing[passings];
    memset(m, 0, sizeof *m);
    for (int j = 0; j < 3; j++) {
        m->origin[j] = (lo[j] + hi[j]) / 2;
        if (!((hi[j] - lo[j]) / 2 <= half)) half = (hi[j] - lo[j]) / 2;
    }
    if (!(half < 1e7f) || !(uv < 1e6f)) { if (st.odd_loose++ < 8) LOG("DRAW: loose primitives as big as %g, texture %g\n", half, uv); return; }
    m->scale = half / 32000;
    m->uv_scale = uv / 32000;
    m->v = scar_be_alloc_frame(vn * sizeof *m->v);
    m->i = scar_be_alloc_frame((boxes ? 6 * n : 3 * n) * sizeof *m->i);
    if (!m->v || !m->i) { st.lost++; return; }
    if (loose.clip < (const float (*)[4])now->clip[0] || loose.clip >= (const float (*)[4])now->clip[CLIPS]) {      /* begun in the frame before */
        if (clips == CLIPS) { st.lost++; return; }
        memcpy(now->clip[clips], loose.clip, 64);
        memset(clip_from, 255, sizeof clip_from);
        loose.clip = (const float (*)[4])now->clip[clips++];
    }
    ScarItem *t = item_nth(items);
    *t = loose;
    cut_out(t);
    if (placed) { memset(t->cam, 0, sizeof t->cam); for (int j = 0; j < 4; j++) t->cam[j][j] = 1; }
    float left = 1e9f, right = -1e9f, low = 1e9f, top = -1e9f, seen[4][4];
    const float by_scale = 1 / m->scale, by_uv = 1 / m->uv_scale;     /* (as in places_out) */
#ifdef __ARM_NEON
    const float32x4_t middle = {m->origin[0], m->origin[1], m->origin[2], 0};
    float32x2_t least = {left, low}, most = {right, top};
#endif
    mul(seen, (const float (*)[4])t->cam, t->clip);
    for (uint32_t k = 0; k < vn; k++) {
        const float *q = a[k].x;
        ScarVertex v;
#ifdef __ARM_NEON
        if (scar_draw_quick) {
            vst1_s16(v.p, vset_lane_s16(0, vmovn_s32(vcvtq_s32_f32(vmulq_n_f32(vsubq_f32(vld1q_f32(q), middle), by_scale))), 3));
            const int32x2_t w = vcvt_s32_f32(vmul_n_f32(vld1_f32(a[k].uv), by_uv));
            vst1_lane_s32((int32_t *)(void *)v.uv, vreinterpret_s32_s16(vmovn_s32(vcombine_s32(w, w))), 0);
        } else
#endif
        {
            for (int j = 0; j < 3; j++) v.p[j] = (int16_t)((q[j] - m->origin[j]) * by_scale);
            v.p[3] = 0;
            for (int j = 0; j < 2; j++) v.uv[j] = (int16_t)(a[k].uv[j] * by_uv);
        }
        memcpy(v.c, a[k].c, 4);
        if (lit) for (int j = 0; j < 4; j++) {
            const float e = j < 3 ? a[k].nrm[j] * 127 : 0;
            v.c[j] = (uint8_t)(int8_t)(e > 127 ? 127 : e < -127 ? -127 : e);
        }
        m->v[k] = v;
        if (placed) continue;                                         /* where it is in the picture is for the HUD alone */
        const float cw = q[0] * seen[0][3] + q[1] * seen[1][3] + q[2] * seen[2][3] + seen[3][3], back = cw > 0.01f ? 1 / cw : 0;
        const float at = back * (q[0] * seen[0][0] + q[1] * seen[1][0] + q[2] * seen[2][0] + seen[3][0]);
        const float up = back * (q[0] * seen[0][1] + q[1] * seen[1][1] + q[2] * seen[2][1] + seen[3][1]);
#ifdef __ARM_NEON
        const float32x2_t here = {at, up};
        least = vmin_f32(least, here);
        most = vmax_f32(most, here);
    }
    left = vget_lane_f32(least, 0); low = vget_lane_f32(least, 1); right = vget_lane_f32(most, 0); top = vget_lane_f32(most, 1);
#else
        if (up < low) low = up;
        if (up > top) top = up;
        if (at < left) left = at;
        if (at > right) right = at;
    }
#endif
    if (t->on_top && !placed && left < -0.98f && right > 0.98f && clips < CLIPS) {     /* it covers the 4:3 picture: here the whole 16:9 one */
        float (*own)[4] = now->clip[clips++];
        memcpy(own, t->clip, 64);
        memset(clip_from, 255, sizeof clip_from);
        for (int i = 0; i < 4; i++) own[i][0] *= 4 / 3.0f;
        t->clip = (const float (*)[4])own;
    }
    if (!placed) {
        const float by = boxes ? 0 : hud_side(left, right, top);
        if (by != 0) t->clip = clip_moved(t->clip, by);
        if (map_seen && t->tex && !t->scissored) {                    /* the game's own frame around the map */
            const float a = (left + by + 1) * 320, b = (right + by + 1) * 320, c = (1 - top) * 224, d = (1 - low) * 224;
            if (a < map_cut[0] && b > map_cut[1] + 1 && c < map_cut[2] && d > map_cut[3] + 1 && b - a < 2.0f * (map_cut[1] - map_cut[0])) map_framed = 1;
        }
    }
    uint16_t *to = m->i;                                              /* (written once, in order: the GPU's memory) */
    if (boxes) for (uint32_t k = 0; k < 4 * n; k += 4, to += 6) { to[0] = k; to[1] = to[4] = k + 1; to[2] = to[3] = k + 2; to[5] = k + 3; }
    else for (uint32_t k = 0; k + 2 < n; k += prim == 3 ? 3 : 1, to += 3) { to[0] = prim == 5 ? 0 : k; to[1] = k + 1; to[2] = k + 2; }
    m->in = (uint32_t)(to - m->i);
    if (lit) {
        m->lit = 1;
        m->normal_scale = 1 / 127.0f;
        memcpy(now->light[lights], loose_light, sizeof loose_light);
        t->light = lights++;
        if (loose_person) t->blend = t->full = 0;                     /* as the rest of them (scar_draw_part): what the shadows take goes into the alpha */
    }
    for (uint32_t k = runs_before; k < runs; k++) { run[k].v = m->v; for (int j = 0; j < 2; j++) run[k].way[j] /= m->scale; }
    m->vn = vn;
    t->mesh = m;
    flare_of(t, a[0].c[3]);
    passings++;
    items++;
    if (in_sky()) sky_takes();
    st.loose++;
}
/* pure3d::ps2VertexFadeShader: the alpha goes from one value to another between two distances (far models of buildings: 0 up to 200 m) */
static void fade_of(ScarItem *t, uint32_t shader)
{
    t->fade[0] = t->fade[1] = 1;
    t->fade[2] = t->fade[3] = 0;
    if (t->glass) t->fade[0] = t->fade[1] = t->fix;
    if (gw(shader) != 0x801B60) return;
    float a[2], d[2];
    memcpy(a, hle_ram + shader + 0x70, 8);
    memcpy(d, hle_ram + shader + 0x80, 8);
    if (!(d[1] > d[0])) return;
    t->fade[0] = a[0] / 128;
    t->fade[1] = a[1] / 128;
    t->fade[2] = d[0];
    t->fade[3] = 1 / (d[1] - d[0]);
}

/* the colour the simple materials were sent with: night darkens the gardens by it */
static void tint_of(ScarItem *t, uint32_t shader)
{
    const uint32_t vt = gw(shader);
    if (vt == 0x7FD3B0 && t->mesh && t->mesh->lit && gw(RAM(gw(shader + 24)) + 12) != 0x560) { t->tint[0] = t->tint[1] = t->tint[2] = 1; return; }     /* its lit program (0x3a2) does not look at the colour: what is there is another draw's */
    const float *c = use_known ? state_of[known_k].colour : r_colour;
    t->tint[0] = t->tint[1] = t->tint[2] = 1;
    const int stain = vt == 0x8018F0 && t->mesh && !t->mesh->lit;     /* what lies on the ground: painted shadows, dirt, cracks (0x3ea) */
    if ((vt != 0x7FD3B0 && vt != 0x801B60 && vt != 0x801A70 && vt != 0x8019B0 && !stain) || (c[0] == 1 && c[1] == 1 && c[2] == 0)) return;    /* 1 1 0: scales of a texture */
    for (int j = 0; j < 3; j++) if (!(c[j] >= 0 && c[j] <= 8)) return;
    memcpy(t->tint, c, 12);
}
/* the program at 0x560 also multiplies the alpha by the material's: the game hides the clouds of another weather with it */
static void clear_of(ScarItem *t, uint32_t shader)
{
    const float a = use_known ? state_of[known_k].clear : r_clear;
    if (gw(shader) != 0x7FD3B0 || gw(RAM(gw(shader + 24)) + 12) != 0x560 || !(a >= 0 && a < 1)) return;
    t->fade[0] *= a;
    t->fade[1] *= a;
}
/* the shine of streets, SpecularShader's second pass, as the game's VU1 program at 0x779e20 makes it (entries 0x3b2 and 0x4ff; compared with it in
   11700 colours: 1 of 255 apart). Only the first light counts, thrown back by a level ground, and the eye is taken 25 m above it:
     colour = light 0 x (direction to that eye . light thrown back) ^ 2.8 x strength x (1 - (distance within near .. far - near) / range) x the vertex's alpha
   and the GS multiplies it by the picture's alpha, where the first pass left the brightness of light 0 on the ground; from 128 on nothing is added (DATE).
   The game's textures of streets have no alpha of their own. light: the directions; L0; the eye from the mesh's origin and the strength; near, 1 / range,
   exponent; L0's brightness by colour. 0: too far to be seen */
static int shine_of(ScarItem *t, const ScarMesh *m, uint32_t shader, const uint8_t *c)
{
    const uint32_t a = RAM(gw(shader + 24));
    float p[12], eye[3], d[3][4], l0[3];
    if (a < 0x100000 || a > HLE_RAM_SIZE - 48 || lights == LIGHTS) return 0;
    memcpy(p, hle_ram + a, 48);                                       /* near, far, range, (program), (power), power, height, 0, strength */
    memcpy(eye, c + 0x1D0, 12);
    memcpy(d, c + 0x140, 48);
    memcpy(l0, c + 0x170, 12);
    if (!(p[2] > 0) || !(p[8] > 0) || !(l0[0] + l0[1] + l0[2] > 0) || !(d[1][0] > 0)) return 0;
    float far2 = 0;
    const float at[3] = {eye[0], p[6], eye[2]};
    for (int j = 0; j < 3; j++) { const float e = at[j] < m->bounds[j] ? m->bounds[j] - at[j] : at[j] > m->bounds[3 + j] ? at[j] - m->bounds[3 + j] : 0; far2 += e * e; }
    if (far2 > p[1] * p[1]) return 0;
    float (*l)[4] = now->light[lights];
    memcpy(l, d, 48);
    memset(l[3], 0, 5 * 16);
    memcpy(l[3], l0, 12);
    l[4][0] = eye[0] - m->origin[0]; l[4][1] = p[6]; l[4][2] = eye[2] - m->origin[2]; l[4][3] = p[8];
    l[5][0] = p[0]; l[5][1] = 1 / p[2]; l[5][2] = p[5];
    l[6][0] = 0.299f * l0[0]; l[6][1] = 0.587f * l0[1]; l[6][2] = 0.114f * l0[2];
    t->light = lights++;
    /* after the shadows on the ground the picture's alpha holds how much each place shines (shine_starts): the GPU weighs by it. Without that step it is
       what the first pass left there, worked out by the vertex shader */
    ground = d[1][0] * (l[6][0] + l[6][1] + l[6][2]) / 128;
    if (!(ground < 1)) ground = 0;
    l[6][3] = shine_on;
    t->shine = 1;
    t->blend = shine_on ? 5 : 2;
    t->fix = 2;                                                       /* the shader gives half, to stay under 1 */
    t->cut = 0; t->limit = 0; t->no_depth_write = 1; t->on_top = 0; t->glass = 0; t->mask = 1;
    return 1;
}
static void shine_colour(const ScarMesh *m, const float l[8][4], const int16_t *p, const int8_t *n, float alpha, float o[3])      /* for the dump: as the Vita's vertex shader */
{
    const float v[3] = {l[4][0] - p[0] * m->scale, l[4][1], l[4][2] - p[2] * m->scale}, far = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    float s = (v[1] * l[1][0] - v[0] * l[0][0] - v[2] * l[2][0]) / far, e = 0, y;
    for (int j = 0; j < 3; j++) e += n[j] * m->normal_scale * l[j][0];
    float fade = (far - l[5][0]) * l[5][1];
    fade = fade < 0 ? 1 : fade > 1 ? 0 : 1 - fade;
    s = s > 0 ? powf(s, l[5][2]) * l[4][3] * fade * alpha : 0;
    y = (e > 0 ? e : 0) * (l[6][0] + l[6][1] + l[6][2]);
    if (y >= 128) y = 0;
    if (l[6][3] > 0) y = 128;
    for (int j = 0; j < 3; j++) { const float x = l[3][j] * s; o[j] = (x > 255 ? 255 : x) * y / 128 / 2; }
}

/* the blood on clothes, CharacterShader's third pass (VU1 program at 0x412): where somebody was hit the game sets the fourth number of a bone's matrix,
   in its third row for the back and in its fourth for the front, and the vertices led by that bone on that side get the second texture over the first */
static void blood_on(const ScarItem *of, uint32_t shader)
{
    const ScarMesh *m = of->mesh;
    const uint32_t first = m->bone_base - 0x380, a = RAM(gw(shader + 0x88));
    uint32_t hit[2] = {0, 0};
    for (uint32_t b = 0; b < SCAR_BONES && first + 4 * b + 4 <= 128; b++)
        for (int j = 0; j < 2; j++) if (vu_bones[first + 4 * b + 2 + j][3] > 0.5f) hit[j] |= 1u << b;
    hit[0] &= m->wounds[0];
    hit[1] &= m->wounds[1];
    if (!(hit[0] | hit[1]) || a < 0x100000 || a > HLE_RAM_SIZE - 256 || gw(a) != 0x7FDEE0) return;
    if (items == ITEMS) { st.lost++; return; }
    ScarItem *t = item_nth(items);
    *t = *of;
    t->tex = texture_get(shader + 0x88 - 16);
    if (!t->tex) return;
    memcpy(t->wounds, hit, sizeof hit);
    t->blend = 1; t->cut = 0; t->limit = 0; t->mask = 1; t->no_depth_write = 1; t->glass = 0;
    items++;
    st.blood++;
}

static void volume_begin(int kind, uint32_t ctx, uint32_t buffer)
{
    const uint8_t *c = constants(ctx);
    volume_out();
    volume_on = 0;
    if (!c) return;
    memset(&volume, 0, sizeof volume);
    volume.shadow = 1;
    volume.mask = 3;
    volume.no_depth_write = 1;
    volume.kind = kind;
    volume.fade[0] = volume.fade[1] = volume.tint[0] = volume.tint[1] = volume.tint[2] = 1;
    memcpy(volume.cam, c + 0x40, 64);
    volume.clip = clip_get(c);
    if (!volume.clip) { st.lost++; return; }
    if (kind == 2) { volume_on = 1; return; }
    const uint32_t block = RAM(gw(buffer + 24)), size = gw(buffer + 28);
    if (block < 0x4000 || size < 64 || size > HLE_RAM_SIZE - block) return;
    const ScarMesh *m = mesh_get(block, size);
    if (!m || items + 2 >= ITEMS) { st.lost++; return; }
    if (!m->in || m->skinned || m->mixed) return;
    ScarItem *t = item_nth(items++);
    *t = volume;
    t->mesh = m;
    volumes = 1;
    st.volumes++;
}

/* the grid is made once: 40 squares of the picture's width and some at each side, 56 lines */
#define SEA_W (40 + 2 * SCAR_SEA_LEFT)
#define SEA_H 56
void scar_draw_sea(uint32_t renderer)
{
    if (!scar_draw_on || !scar_draw_seas || sea_seen) return;
    const uint32_t at = RAM(gw(RAM(renderer) + 16)), foam = RAM(gw(RAM(renderer) + 12));
    if (at < 0x100000 || at > HLE_RAM_SIZE - sizeof now->sea.row || foam < 0x100000 || (foam & 3) || !visible() || !(hle_ram[RAM(renderer) + 24] & 1)) return;
    static ScarMesh grid;
    static uint64_t made;
    if (!grid.v || made != st.resets) {
        memset(&grid, 0, sizeof grid);
        grid.v = scar_be_alloc(0, (SEA_W + 1) * (SEA_H + 1) * sizeof *grid.v);
        grid.i = scar_be_alloc(0, SEA_W * SEA_H * 6 * sizeof *grid.i);
        if (!grid.v || !grid.i) { grid.v = NULL; st.lost++; return; }
        for (int j = 0; j <= SEA_H; j++) for (int i = 0; i <= SEA_W; i++) {
            ScarVertex v = {{(int16_t)(i - SCAR_SEA_LEFT), (int16_t)j, 0, 0}, {0, 0}, {0, 0, 0, 0}};
            grid.v[grid.vn++] = v;
            if (i == SEA_W || j == SEA_H) continue;
            const uint16_t a = (uint16_t)(j * (SEA_W + 1) + i), b = a + SEA_W + 1, two[6] = {a, a + 1, b, b, a + 1, b + 1};
            memcpy(grid.i + grid.in, two, sizeof two);
            grid.in += 6;
        }
        grid.scale = grid.uv_scale = grid.normal_scale = 1;
        made = st.resets;
    }
    if (volumes | volume_n) shade_people();
    wipe();
    if (items == ITEMS || clips == CLIPS) { st.lost++; return; }
    ScarSea *s = &now->sea;
    memcpy(s->row, hle_ram + at, sizeof s->row);
    for (uint32_t k = 0; k < SCAR_SEA_ROWS; k++) if (k && (k < 20 || (k >= 28 && k < 62) || k > 88)) for (int j = 0; j < 4; j++) if (!(s->row[k][j] > -1e30f && s->row[k][j] < 1e30f)) return;
    if (!(s->row[16][1] < 0) || !(s->row[19][1] > 0)) return;
    const float turn = 1 / s->row[19][1];
    for (int j = 0; j < 2; j++) s->base[j] = floorf(s->row[91][2 * j] / turn) * turn;
    uint8_t c[0x130];                                                 /* the matrix and the picture where clip_of has them */
    memset(c, 0, sizeof c);
    memcpy(c + 0x80, s->row[1], 64);
    memcpy(c + 0x110, s->row[5], 8);
    memcpy(c + 0x120, s->row[6], 8);
    ScarItem *t = item_nth(items);
    memset(t, 0, sizeof *t);
    memset(clip_from, 255, sizeof clip_from);
    clip_of(now->clip[clips], c);
    t->clip = (const float (*)[4])now->clip[clips++];
    for (int j = 0; j < 4; j++) t->cam[j][j] = 1;
    for (int j = 0; j < 3; j++) t->cam[3][j] = -s->row[91][j];
    t->mesh = &grid;
    t->tex = texture_get(foam - 4);                                   /* the texture is the fourth word of it: as if a material had it at 16 */
    if (!t->tex) { st.lost++; return; }
    t->sea = s;
    t->blend = 1;
    t->mask = 1;
    t->shader = RAM(renderer);
    t->fade[0] = t->fade[1] = t->tint[0] = t->tint[1] = t->tint[2] = 1;
    items++;
    sea_seen = 1;
    st.seas++;
}

/* what 0x657780 does with six passes and four palettes of 256 colours; three of those are straight lines (or level), so their ends say all:
     [0] grey taken away by G, 0 from some point on; [3] the tone by L, and in its alpha how much the soft picture stays out. Checked against the PS2's own passes */
void scar_draw_rage(uint32_t renderer)
{
    if (!scar_draw_on || !scar_draw_rages || rage_seen || !visible()) return;
    const uint32_t of = RAM(gw(RAM(renderer) + 4));
    if (of < 0x100000 || of > HLE_RAM_SIZE - 0x400 || (of & 3)) return;
    const uint32_t o = RAM(gw(of + 0x3b4));
    if (o < 0x100000 || o > HLE_RAM_SIZE - 0x80 || (o & 3) || !hle_ram[o + 0x51]) return;
    const uint8_t *pal[2];
    for (int k = 0; k < 2; k++) {
        const uint32_t t = RAM(gw(o + 0x38 + 12 * k));
        if (t < 0x100000 || t > HLE_RAM_SIZE - 0x40 || (t & 3)) return;
        const uint32_t d = RAM(gw(t + 0x20));
        if (d < 0x100000 || d > HLE_RAM_SIZE - 1024 || (d & 3)) return;
        pal[k] = hle_ram + d;
    }
    if (volumes | volume_n) shade_people();
    ScarItem *t = sheet(128);
    if (!t) return;
    ScarRage *r = &now->rage;
    for (int j = 0; j < 3; j++) { r->tone[j] = pal[1][j] / 255.0f; r->slope[j] = (pal[1][4 * 255 + j] - pal[1][j]) / 255.0f; }
    r->glow = pal[1][4 * 255 + 3] < 128 ? ((128 - pal[1][4 * 255 + 3]) >> 1) / 128.0f : 0;
    r->dark = pal[0][0] / 255.0f;
    r->fall = (pal[0][0] - pal[0][4 * 64]) / 64.0f;
    t->rage = r;
    rage_seen = 1;
    st.rages++;
}

/* LayeredShader and LightmapShader keep the state of their two passes themselves, 0x48 apart: PRMODE at +0x30 (bit 6: blends), ALPHA at +0x40 */
static uint64_t layer_blending(uint32_t shader, int upper)
{
    const uint8_t *s = hle_ram + shader + 0x48 * upper;
    return s[0x30] >> 6 & 1 ? rd64(s + 0x40) : 0x0A;
}
/* the second texture over the first: tracks and dirt on the ground. The game's VU1 program (0x3bd) draws each piece twice, with the light of the first pass, the
   second texture's own s t and the alpha its vertices have for it; the picture's alpha stays */
static void layer_on(const ScarItem *of, uint32_t n, uint32_t block, uint32_t size, uint32_t shader)
{
    const ScarMesh *m = mesh_get(block | UPPER, size);
    if (!m || !m->in || items + n > ITEMS) { st.lost++; return; }
    const uint64_t blending = layer_blending(shader, 1);
    ScarItem t = *of;
    t.mesh = m;
    no_texture = 0;
    t.tex = texture_get(shader + 0x48);
    if (!t.tex || no_texture) { st.lost++; return; }
    look(&t, &blending);
    if (t.blend == 5 || t.blend == 6) return;
    t.mask = 1; t.no_depth_write = 1;
    for (uint32_t k = 0; k < n; k++) {
        ScarItem *const it = item_nth(items++);
        *it = t;
        memcpy(it->cam, of[k].cam, sizeof it->cam);
    }
    st.layers++;
}

/* After what blends (the last item) the PS2 puts light 0's share into the picture's alpha, for the shadows. Leaves are near enough with what WHOLE_OVER (scar_draw_gxm.c)
   leaves there; walls and signs are not: a second draw, of the alpha alone */
static void light_left(void)
{
    ScarItem *const a = item_nth(items - 1);
    a->full = a->cut;
    if (a->cut || a->mask || a->no_depth_write || a->on_top || items == ITEMS) return;
    ScarItem *const c = item_nth(items++);
    *c = *a;
    c->blend = 0; c->mask = 2; c->tex = NULL; c->no_depth_write = 1;
    st.left++;
}

/* what the test of the alpha refuses, the GS still paints, but without its depth. One draw cannot do both: the soft edges of leaves and grass (see look) also hid what
   is drawn after them, and near the eye those are wide: grass before the camera left holes in the tiger's cut and in the bushes behind it, through to the sky.
   So the last item, when it comes near, is made two: what passes, with its depth, and then all of it where the first did not go: at its own depth nothing passes twice */
static void soft_edges(void)
{
    ScarItem *const a = item_nth(items - 1);
    const ScarMesh *const m = a->mesh;
    const float *const b = m->bounds;
    if (!a->edges || !(scar_draw_soft > 0) || a->no_depth_write || a->on_top || m->skinned || items == ITEMS || !(b[3] >= b[0] && b[4] >= b[1] && b[5] >= b[2])
        || b[3] - b[0] > 400 || b[5] - b[2] > 400) return;            /* (rows of trees across the whole map are not near) */
    float far2 = 0;
    for (int i = 0; i < 3; i++) {                                     /* from the eye to the box */
        const float *const r = a->cam[i], by = r[0] * r[0] + r[1] * r[1] + r[2] * r[2];
        const float eye = by > 0 ? -(a->cam[3][0] * r[0] + a->cam[3][1] * r[1] + a->cam[3][2] * r[2]) / by : 0;
        const float e = eye < b[i] ? b[i] - eye : eye > b[3 + i] ? eye - b[3 + i] : 0;
        far2 += e * e * by;
    }
    if (far2 > scar_draw_soft * scar_draw_soft) return;
    ScarItem *const c = item_nth(items++);
    *c = *a;
    a->limit = a->edges;
    c->cut = 0; c->limit = 0; c->no_depth_write = 2;
    st.soft++;
}

/* the lights of a thing drawn many times stand in the space all its copies share: turned into the k-th copy's own, where its normals are */
static uint32_t light_turned(uint32_t k, uint32_t first)
{
    static uint32_t last;
    if (k && alike(copy[k], copy[k - 1], 11)) return last;
    const float (*const d)[4] = (const float(*)[4])now->light[first];
    float o[3][4];
    for (int j = 0; j < 3; j++) {
        const float *const r = copy[k][j], len = r[0] * r[0] + r[1] * r[1] + r[2] * r[2], by = len > 0 ? 1 / sqrtf(len) : 0;
        for (int l = 0; l < 4; l++) o[j][l] = (r[0] * d[0][l] + r[1] * d[1][l] + r[2] * d[2][l]) * by;
    }
    if (lights == LIGHTS) return last = first;
    memcpy(now->light[lights], o, sizeof o);
    memcpy(now->light[lights][3], d[3], 5 * 16);
    return last = lights++;
}

static float world_light[8][4];
static int world_known;
/* The pieces of a picture come in nearly the same order as in the last one: which came AFTER places after this one then is asked for now, what we keep of it and of
   its material and what is looked at in the game's memory, so that it is there when its turn comes. So are the places in our lists it will be written to */
#define AFTER 4
static void soon(uint32_t block, uint32_t shader)
{
    static struct { uint32_t block, shader; } after[MESHES];
    static uint32_t last[AFTER], n;
    const uint32_t k = MESH_AT(block), old = last[n % AFTER];
    after[old].block = block; after[old].shader = shader;
    last[n++ % AFTER] = k;
    const uint8_t *const to = (const uint8_t *)item_nth(items + 2);
    if (items + 2 < ITEMS) for (uint32_t j = 0; j < sizeof(ScarItem); j += 32) ahead(to + j);
    const uint32_t b = after[k].block, s = after[k].shader;
    if (!b) return;
    const uint8_t *const m = (const uint8_t *)&mesh[MESH_AT(b)], *const p = hle_ram + b, *const q = hle_ram + s;
    ahead(m); ahead(m + 32); ahead(m + 64); ahead(m + 96);
    ahead(p + 16); ahead(p + 48); ahead(p + 80); ahead(p + 112);
    ahead(q); ahead(q + 32); ahead(q + 64); ahead(&known[KNOWN_AT(s)]);
}
static void take_mesh(int kind, uint32_t ctx, uint32_t shader, uint32_t buffer)
{
    if (!scar_draw_on) return;
    ctx = RAM(ctx);
    if (kind == 1 || kind == 2) { volume_begin(kind, ctx, buffer); return; }
    if (volumes | volume_n) shade_people();
    if (!shader) shader = gw(ctx + 1044);
    if (gw(shader) == 0x7FD350) return;
    const uint32_t block = RAM(gw(buffer + 24)), size = gw(buffer + 28);
    if (block < 0x4000 || size < 64 || size > HLE_RAM_SIZE - block) return;
    const uint8_t *c = constants(ctx);
    if (!c) return;
    if (!visible()) return;
    soon(block, RAM(shader));
    const ScarMesh *m = mesh_get(block, size);
    if (!m) { st.lost++; return; }
    if (!m->in) return;
    if ((m->lit && lights == LIGHTS) || (m->skinned && skins == SKINS)) { st.lost++; return; }
    if (in_shade()) shine_starts();
    /* (a draw that did not run left no state: r_test is still that of the sheet that cleared the depth. By it the clearing waited, and wiped the scenery) */
    if (((use_known ? state_of[known_k].test : r_test) >> 17 & 3) != 1) wipe();
    if (items == ITEMS) { st.lost++; return; }
    ScarItem *const it = item_nth(items);                           /* made in its place */
#define t (*it)
    float cam[4][4];
    memset(&t, 0, offsetof(ScarItem, cam));
    memset(&t.bones, 0, sizeof t - offsetof(ScarItem, bones));
    t.mesh = m;
    t.shader = RAM(shader);
    t.kind = kind;
    no_texture = 0;
    int layers = 0;
    uint64_t blending;
    const uint32_t passes = gw(RAM(shader)) == 0x801760 ? RAM(gw(RAM(shader) + 236)) : 0;      /* a car's four: base, glow of the paint, shine, dirt; only the base here */
    if (passes >= 0x100000 && passes < HLE_RAM_SIZE - 512) {
        const uint64_t live[3] = {r_alpha, r_test, r_zbuf};
        t.tex = texture_get(passes - 16);
        r_alpha = rd64(hle_ram + passes + 24); r_test = 0x50000; r_zbuf = 0;
        look(&t, NULL);
        t.full = 0;
        r_alpha = live[0]; r_test = live[1]; r_zbuf = live[2];
        st.cars++;
    } else {
        const uint32_t vt = gw(RAM(shader));
        const int second = vt == 0x801700 && gw(SECOND);
        layers = m->layered && (vt == 0x7FD280 || vt == 0x801880);
        t.tex = texture_get(second ? shader + 32 : shader);            /* the shine's own texture is the second one, at +48 */
        if (layers) blending = layer_blending(RAM(shader), 0);
        look(&t, layers ? &blending : NULL);
        if (second) {
            if (!m->lit || m->skinned || m->mixed == 2 || !t.tex || !shine_of(&t, m, RAM(shader), c)) { st.shine++; return; }
        }
    }
    /* marks over everything, whatever stands before them, in the alpha alone (0x801950): strips along a beach, how much surf there is. The PS2 first puts the picture's alpha away and
       makes it 0, and gives it back after the sea. Left there, the shadows of cars had bands of them: black, and with bright edges. The back end draws them with the sea (is_surf) */
    if (t.mask == 2 && t.blend == 1 && t.on_top && gw(RAM(shader)) == 0x801950) st.put_back++;
    if (no_texture) { st.lost++; return; }
    cut_out(&t);
    fade_of(&t, RAM(shader));
    tint_of(&t, RAM(shader));
    if (!passes) clear_of(&t, RAM(shader));
    if (t.blend == 1 && t.mask == 1 && t.fade[0] <= 0 && t.fade[1] <= 0) return;      /* nothing to see */
    t.clip = clip_get(c);
    if (!t.clip) { st.lost++; return; }
    if (t.scissored) {
        const float by = hud_side(-1, t.scissor[1] < 320 ? -0.5f : 1, 1 - t.scissor[2] / 224.0f);
        if (by != 0) t.clip = clip_moved(t.clip, by);
    }
    if (m->mixed && !t.shine) { t.mix = 1; if (m->mixed == 2) memcpy(&t.mix, c + 0x108, 4); if (!(t.mix >= 0 && t.mix <= 1)) t.mix = 1; }
    /* people, and what hangs on one bone of them alone (a head, a collar): the same shader, without bones */
    const int person = m->skinned || (m->lit && !t.shine && gw(RAM(shader)) == 0x8017C0);
    if (m->lit && !t.shine) {
        /* the constants of a draw with a matrix of its own have the lights turned into that thing's space. The draws of copies (kind 5) make none: what lies there is
           of the thing before them, and theirs are the lights of the scenery (kind 4), that stand in the world */
        float (*const l)[4] = now->light[lights];
        if (kind == 5 && world_known) memcpy(l, world_light, sizeof world_light);
        else {
            memcpy(l, c + 0x140, 3 * 16);
            memcpy(l[3], c + 0x170, 5 * 16);
            l[3][3] = 1;
            if (kind == 4) { memcpy(world_light, l, sizeof world_light); world_known = 1; }
        }
        /* how much of light 0 the shadows may take from people: 1 outside, 0 in rooms, where CharacterShader's second pass (0x6d3368) leaves an alpha of 0. In a number of
           light 0's colour that nothing else uses: 1 for all but people */
        if (person) { const uint32_t k = gw(0x8084AC); memcpy(&l[3][3], &k, 4); }
        t.light = lights++;
    }
    if (person) t.blend = t.full = 0;                                 /* the state left is that of its second pass, not drawn here */
    if (m->skinned) {
        const uint32_t first = m->bone_base - 0x380;
        memset(now->bones[skins], 0, sizeof now->bones[0]);
        for (uint32_t b = 0; b < SCAR_BONES && first + 4 * b + 4 <= 128; b++)
            for (int j = 0; j < 3; j++) for (int i = 0; i < 4; i++) now->bones[skins][3 * b + j][i] = vu_bones[first + 4 * b + i][j];
        t.bones = skins++;
        st.skinned++;
    }
    /* the scenery: from the context, right even when the game's own code did not run (the constants' 0xC0 is still the last frame's for the first draws) */
    memcpy(cam, kind >= 3 ? hle_ram + ctx + 0x10 : c + 0x40, 64);
    const uint32_t n = kind == 5 ? copies : 1;
    if (t.full == 2 && (!m->lit || t.blend != 1 || in_sky())) t.full = 0;
    const uint32_t light = (uint32_t)t.light;
    const float tint[3] = {t.tint[0], t.tint[1], t.tint[2]};
    const float limit = t.limit;                                      /* (soft_edges gives the first another: with it the rest, stains and trees far away, lost all but their middle) */
    for (uint32_t k = 0; k < n; k++) {
        if (items == ITEMS) { st.lost++; return; }
        if (k) { item_nth(items)[0] = t; item_nth(items)->limit = limit; }
        if (kind == 5) {
            mul(item_nth(items)->cam, (const float(*)[4])copy[k], (const float(*)[4])cam);
            if (m->lit && !t.shine) item_nth(items)->light = (int)light_turned(k, light);
            if (!m->lit && copy_shade[k] >= 0 && copy_shade[k] < 8) for (int j = 0; j < 3; j++) item_nth(items)->tint[j] = tint[j] * copy_shade[k];
        }
        else memcpy(t.cam, cam, sizeof cam);
        items++;
        if (item_nth(items - 1)->full == 2) light_left();
        if (item_nth(items - 1)->edges && !in_sky()) soft_edges();
    }
    if (in_sky() && n == 1) { sky_takes(); return; }
    if (layers) layer_on(&t, n, block, size, RAM(shader));
    if (m->skinned && gw(t.shader) == 0x8017C0) blood_on(&t, t.shader);
#undef t
}

void scar_draw_mesh(int kind, uint32_t ctx, uint32_t shader, uint32_t buffer)
{
    TIME_IN;
    if (kind >= 3 && !use_known && scar_draw_skip) {                  /* just run: remember what it set */
        const uint32_t s = RAM(shader ? shader : gw(RAM(ctx) + 1044));
        if (scar_draw_skip == 2 && state_of[known_k].shader == s) {
            const int bad = state_of[known_k].alpha != r_alpha || state_of[known_k].test != r_test || state_of[known_k].zbuf != r_zbuf ||
                            memcmp(state_of[known_k].colour, r_colour, sizeof r_colour) || state_of[known_k].clear != r_clear || state_of[known_k].full != r_full || state_of[known_k].clamp != r_clamp;
            if (bad && st.wrong++ < 12)
                LOG("DRAW: remembered state is wrong: kind %d shader %08x of %08x: %llx %llx %llx, now %llx %llx %llx\n", kind, (unsigned)s, (unsigned)gw(s),
                    (unsigned long long)state_of[known_k].alpha, (unsigned long long)state_of[known_k].test, (unsigned long long)state_of[known_k].zbuf,
                    (unsigned long long)r_alpha, (unsigned long long)r_test, (unsigned long long)r_zbuf);
            if (!bad && frame_no - state_of[known_k].frame < 16) goto same;
        }
        state_of[known_k].shader = s;
        state_of[known_k].frame = frame_no - (s >> 5 & 7);            /* (not all to be looked at again in one frame) */
        memcpy(state_of[known_k].colour, r_colour, sizeof r_colour);
        state_of[known_k].clear = r_clear;
        state_of[known_k].full = r_full;
        state_of[known_k].clamp = r_clamp;
        state_of[known_k].alpha = r_alpha;
        state_of[known_k].test = r_test;
        state_of[known_k].zbuf = r_zbuf;
#ifdef SCAR_BESIDE
        if (learnts < 1024) learnt[learnts++] = (uint16_t)known_k;
#endif
    same:;
    }
    take_mesh(kind, ctx, shader, buffer);
    if (r_full == 2) r_full = 0;
    use_known = 0;
    TIME_OUT;
}

/* ------------------------------------------------------------------ room_c.bin */
/* a point of the sea as the Vita's vertex shader works it out (vs_sea): all the VU1 program does but its table of sines, which has 512 steps */
typedef struct { float x[3], colour[3], cover, mirror[2], foam, uv[2]; } SeaPoint;
static void sea_level(const ScarSea *s, float column, float line, float at[3], float to_eye[3])
{
    const float (*r)[4] = s->row;
    const float u = r[13][0] + column * r[16][0], v = r[13][1] + line * r[16][1], x = u * r[29][0] + r[15][0], y = v * (r[29][1] * u + r[29][2]) + r[15][1];
    float p[2][3], len = 0;
    for (int e = 0; e < 2; e++) for (int j = 0; j < 3; j++) p[e][j] = r[10][j] + x * r[11 + e][0] * r[7][j] + y * r[11 + e][1] * r[8][j] + r[11 + e][2] * r[9][j];
    float t = fabsf((p[0][1] - r[17][1]) / (p[0][1] - p[1][1]));
    if (!(t < 1)) t = 1;
    for (int j = 0; j < 3; j++) { at[j] = p[0][j] + (p[1][j] - p[0][j]) * t; to_eye[j] = p[0][j] - p[1][j]; len += to_eye[j] * to_eye[j]; }
    for (int j = 0; j < 3; j++) to_eye[j] /= sqrtf(len);
}
static void sea_point(const ScarSea *s, float column, float line, SeaPoint *o)
{
    const float (*r)[4] = s->row;
    float p[3], v[3], q[3], none[3], near = 0;
    sea_level(s, column, line, p, v);
    if (line >= 1) { sea_level(s, column, line - 1, q, none); near = 0.5f / sqrtf((p[0] - q[0]) * (p[0] - q[0]) + (p[2] - q[2]) * (p[2] - q[2])); }
    float move[3] = {0, 0, 0}, n[3] = {0, 1, 0};
    for (int k = 0; k < 16; k++) {
        const float (*w)[4] = r + 30 + 8 * (k / 4);
        const int e = k & 3;
        float a = w[6][e] * near - 1;
        a = (a < 0 ? 0 : a > 1 ? 1 : a) * w[0][e];
        const float at = w[5][e] * r[17][3] - w[1][e] * p[0] - w[2][e] * p[2], si = a * sinf(at), co = a * cosf(at);
        move[0] += si * w[3][e]; move[1] += co; move[2] += si * w[4][e];
        n[0] -= si * w[1][e]; n[1] -= co * w[7][e]; n[2] -= si * w[2][e];
    }
    float len = 0, dist = 0, nv = 0, nl = 0, shine = 0, eye[3];
    for (int j = 0; j < 3; j++) { o->x[j] = p[j] + move[j]; eye[j] = r[91][j] - o->x[j]; dist += eye[j] * eye[j]; len += n[j] * n[j]; }
    dist = sqrtf(dist); len = 1 / sqrtf(len);
    for (int j = 0; j < 3; j++) { n[j] *= len; nv += n[j] * v[j]; nl += n[j] * r[90][j]; }
    for (int j = 0; j < 3; j++) shine += (2 * nl * n[j] - r[90][j]) * eye[j] / dist;
    shine = shine > 0 ? powf(shine, r[89][3]) : 0;
    shine = (shine > 1 ? 1 : shine) * r[89][0] * 255;
    float far = (dist - r[19][2]) / (r[19][3] - r[19][2]);
    far = far < 0 ? 0 : far > 1 ? 1 : far;
    const float flat = fabsf(nv) > 1 ? 1 : fabsf(nv);
    o->cover = r[18][3] * ((1 - flat) * r[17][0] + r[17][2]) + far;
    if (o->cover > 1) o->cover = 1;
    for (int j = 0; j < 3; j++) { o->colour[j] = r[18][j] + shine; if (o->colour[j] > 255) o->colour[j] = 255; }
    o->mirror[0] = 0.5f + 0.494f * (v[0] - 2 * nv * n[0]);
    o->mirror[1] = 0.5f + 0.494f * (v[2] - 2 * nv * n[2]);
    o->foam = (o->x[1] - r[28][0]) * r[28][1] * r[28][3];
    o->foam = o->foam < 0 ? 0 : o->foam > 1 ? 1 : o->foam;
    for (int j = 0; j < 2; j++) o->uv[j] = (p[2 * j] - s->base[j]) * r[19][1];
}
static void dump(void)
{
    typedef struct { uint32_t v0, vn, i0, in, tex, state; float limit, fix, scale, uv, origin[3]; uint32_t lines; float world[4][4]; } Row;
    typedef struct { uint16_t w, h; uint32_t px, pal; } TexRow;
    FILE *f = fopen(dump_path, "wb");
    const uint32_t all = skies + items;
    const ScarTexture **known = calloc(all + 1, sizeof *known);
    if (!f || !known) { LOG("DRAW: cannot write %s\n", dump_path); if (f) fclose(f); free(known); return; }
    uint32_t nv = 0, ni = 0, nt = 1, px = 1024 + 64, rows = 0;
#define NTH(k) ((k) < skies ? &now->sky[k] : item_nth((k) - skies))
    for (uint32_t k = 0; k < all; k++) {                              /* the sea: two for each line */
        const ScarItem *const it = NTH(k);
        nv += it->sea ? 4 * (SEA_W + 1) * SEA_H : it->mesh->vn; ni += it->sea ? 6 * SEA_W : it->mesh->in;
        rows += it->sea ? 2 * SEA_H : 1;
        const ScarTexture *x = it->tex;
        uint32_t j = 1;
        while (j < nt && known[j] != x) j++;
        if (x && j == nt) { known[nt++] = x; px += 1024 + ((x->w * x->h + 63) & ~63); }
    }
    const uint32_t at_tex = 128, at_row = (at_tex + nt * 12 + 63) & ~63, at_v = (at_row + rows * 120 + 63) & ~63;
    const uint32_t at_i = (at_v + nv * 16 + 63) & ~63, at_px = (at_i + ni * 2 + 63) & ~63;
    const uint32_t h[11] = {1, nt, rows, nv, ni, at_tex, at_row, at_v, at_i, at_px, px};
    const float unit[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}}, lens[4] = {1, 1, 1, 0};     /* clip x, y, w as x, y, z */
    fwrite("ROOM", 1, 4, f); fwrite(h, 4, 11, f); fwrite(unit, 4, 16, f); fwrite(lens, 4, 4, f);
    uint32_t p = 0, v0 = 0, i0 = 0;
    fseek(f, at_px, SEEK_SET);
    for (int i = 0; i < 1088; i++) fputc(i < 1024 ? 128 : 0, f);       /* no texture: white */
    TexRow row = {8, 8, 1024, 0};
    fseek(f, at_tex, SEEK_SET); fwrite(&row, 12, 1, f);
    p = 1088;
    for (uint32_t j = 1; j < nt; j++) {
        const ScarTexture *t = known[j];
        row = (TexRow){t->w, t->h, p + 1024, p};
        fseek(f, at_tex + 12 * j, SEEK_SET); fwrite(&row, 12, 1, f);
        fseek(f, at_px + p, SEEK_SET); fwrite(t->pal, 4, 256, f); fwrite(t->px, 1, t->w * t->h, f);
        p += 1024 + ((t->w * t->h + 63) & ~63);
    }
    uint32_t at_k = 0;
    for (uint32_t k = 0; k < all; k++, at_k++) {
        const ScarItem *t = NTH(k);
        const ScarMesh *m = t->mesh;
        uint32_t j = 1;
        while (j < nt && known[j] != t->tex) j++;
        Row d = {v0, m->vn, i0, m->in, t->tex ? j | (uint32_t)t->clamp << 30 : 0, (t->shadow ? 6u + t->shadow : t->blend) | t->cut << 4 | (t->no_depth_write != 0) << 5 | t->on_top << 6 | (t->scissored ? 128u | (uint32_t)(t->scissor[0] + 128) << 8 | (uint32_t)(t->scissor[1] + 128) << 20 : (uint32_t)t->flare << 8 | (uint32_t)t->flare_k << 10 | (uint32_t)(m->lit && !t->blend) << 20 | (uint32_t)(t->no_depth_write == 2) << 22 | (uint32_t)t->full << 23) | (uint32_t)t->mask << 18, t->limit, t->fix, m->skinned ? 1 / 8000.0f : m->scale, m->uv_scale,
                 {m->origin[0], m->origin[1], m->origin[2]}, (uint32_t)t->scissor[2] | (uint32_t)t->scissor[3] << 16, {{0}}};
        float cl[4][4];
        mul(cl, t->cam, t->clip);
        for (int i = 0; i < 4; i++) { d.world[i][0] = cl[i][0]; d.world[i][1] = cl[i][1]; d.world[i][2] = cl[i][3]; }
        if (t->rage) { d.state = 11; memcpy(d.world, t->rage, sizeof *t->rage); }
        if (k < skies) d.state |= 1u << 24;                           /* into the sky's own picture */
        if (t->sea) {                                                 /* line by line: the mirror by its cover, then the foam added by its own */
            at_k--;
            fseek(f, at_i + 2 * i0, SEEK_SET); fwrite(m->i, 2, 6 * SEA_W, f);
            for (int e = 0; e < 2 * SEA_H; e++) {
                SeaPoint p[2 * (SEA_W + 1)];
                float lo[3], hi[3], half = 1e-6f;
                for (int q = 0; q < 2 * (SEA_W + 1); q++) {
                    sea_point(t->sea, (float)(q % (SEA_W + 1) - SCAR_SEA_LEFT), (float)(e / 2 + q / (SEA_W + 1)), &p[q]);
                    for (int j2 = 0; j2 < 3; j2++) { if (!q || p[q].x[j2] < lo[j2]) lo[j2] = p[q].x[j2]; if (!q || p[q].x[j2] > hi[j2]) hi[j2] = p[q].x[j2]; }
                }
                for (int j2 = 0; j2 < 3; j2++) { d.origin[j2] = (lo[j2] + hi[j2]) / 2; if ((hi[j2] - lo[j2]) / 2 > half) half = (hi[j2] - lo[j2]) / 2; }
                float uv = 1;
                for (int q = 0; e & 1 && q < 2 * (SEA_W + 1); q++) for (int j2 = 0; j2 < 2; j2++) if (fabsf(p[q].uv[j2]) > uv) uv = fabsf(p[q].uv[j2]);
                d.v0 = v0; d.vn = 2 * (SEA_W + 1); d.i0 = i0; d.in = 6 * SEA_W; d.scale = half / 32000; d.uv = uv / 32000; d.lines = 0;
                d.state = e & 1 ? 10 | 1 << 5 : 1 | 1u << 18 | 1u << 25;      /* 25: the texture is the sky's picture */
                fseek(f, at_row + ++at_k * sizeof d, SEEK_SET); fwrite(&d, sizeof d, 1, f);
                fseek(f, at_v + 16 * v0, SEEK_SET);
                for (int q = 0; q < 2 * (SEA_W + 1); q++) {
                    ScarVertex v;
                    memset(&v, 0, sizeof v);
                    for (int j2 = 0; j2 < 3; j2++) { v.p[j2] = (int16_t)((p[q].x[j2] - d.origin[j2]) / d.scale); v.c[j2] = e & 1 ? 255 : (uint8_t)p[q].colour[j2]; }
                    for (int j2 = 0; j2 < 2; j2++) v.uv[j2] = (int16_t)((e & 1 ? p[q].uv[j2] : p[q].mirror[j2]) / d.uv);
                    v.c[3] = (uint8_t)(e & 1 ? p[q].foam * 255 : p[q].cover * 128);
                    fwrite(&v, 16, 1, f);
                }
                v0 += 2 * (SEA_W + 1);
            }
            i0 += 6 * SEA_W;
            continue;
        }
        fseek(f, at_row + at_k * sizeof d, SEEK_SET); fwrite(&d, sizeof d, 1, f);
        fseek(f, at_i + 2 * i0, SEEK_SET); fwrite(m->i, 2, m->in, f);
        fseek(f, at_v + 16 * v0, SEEK_SET);
        for (uint32_t q = 0; q < m->vn; q++) {
            ScarVertex v;
            float skin_n[3];
            if (m->skinned) {                                         /* the Vita's vertex shader does this too; here into 1/8000 of a unit */
                const ScarSkinVertex *s = &m->sv[q];
                const float(*b)[4] = now->bones[t->bones], x[4] = {s->p[0] * m->scale, s->p[1] * m->scale, s->p[2] * m->scale, 1};
                float y[3] = {0, 0, 0};
                memset(skin_n, 0, sizeof skin_n);
                for (int e = 0; e < 4; e++) for (int j2 = 0; j2 < 3; j2++) {
                    const float *w = b[3 * s->bone[e] + j2], g = s->weight[e] / 255.0f;
                    y[j2] += g * (w[0] * x[0] + w[1] * x[1] + w[2] * x[2] + w[3]);
                    skin_n[j2] += g * (w[0] * s->n[0] + w[1] * s->n[1] + w[2] * s->n[2]);
                }
                memset(&v, 0, sizeof v);
                for (int j2 = 0; j2 < 3; j2++) v.p[j2] = (int16_t)(y[j2] * 8000);
                memcpy(v.uv, s->uv, 4);
            } else if (m->mixed) {
                const ScarSkinVertex *s = &m->sv[q];
                memset(&v, 0, sizeof v);
                memcpy(v.p, s->p, 6);
                memcpy(v.uv, s->uv, 4);
                for (int j2 = 0; j2 < 3; j2++) skin_n[j2] = s->n[j2];
            } else {
                v = m->v[q];
                for (int j2 = 0; j2 < 3; j2++) skin_n[j2] = (int8_t)v.c[j2];
            }
            if (t->shine) {
                float x[3];
                const int8_t n[3] = {(int8_t)skin_n[0], (int8_t)skin_n[1], (int8_t)skin_n[2]};
                shine_colour(m, (const float(*)[4])now->light[t->light], v.p, n, m->mixed ? m->sv[q].bone[3] / 128.0f : 1, x);
                for (int j2 = 0; j2 < 3; j2++) v.c[j2] = (uint8_t)(x[j2] + 0.5f);
                v.c[3] = 128;
            } else if (m->lit) {                                      /* the Vita's vertex shader does this */
                float c[3];
                const float sunny = m->mixed ? 1 + m->sv[q].n[3] * m->normal_scale : 1;
                const float(*l)[4] = now->light[t->light];
                for (int j2 = 0; j2 < 3; j2++) c[j2] = l[7][j2];
                for (int e = 0; e < 4; e++) {
                    float s = 0;
                    for (int j2 = 0; j2 < 3; j2++) s += skin_n[j2] * m->normal_scale * l[j2][e];
                    if (!e) s *= sunny;
                    if (s > 0) for (int j2 = 0; j2 < 3; j2++) c[j2] += s * l[3 + e][j2];
                }
                for (int j2 = 0; j2 < 3; j2++) v.c[j2] = c[j2] > 255 ? 255 : (uint8_t)(c[j2] + 0.5f);
                v.c[3] = 128;
                if (m->mixed) {
                    const ScarSkinVertex *s = &m->sv[q];
                    for (int j2 = 0; j2 < 3; j2++) {
                        const float day = s->bone[j2] * (c[j2] > 255 ? 255 : c[j2]) / 255, x = s->weight[j2] + (day - s->weight[j2]) * t->mix;
                        v.c[j2] = (uint8_t)(x + 0.5f);
                    }
                    v.c[3] = s->weight[3];
                }
                if (!t->blend) {                                      /* how much of the light is light 0's: the shadows take it away */
                    float s = 0;
                    for (int j2 = 0; j2 < 3; j2++) s += skin_n[j2] * m->normal_scale * l[j2][0];
                    s = s > 0 ? s * sunny * (0.299f * l[3][0] + 0.587f * l[3][1] + 0.114f * l[3][2]) * l[3][3] : 0;
                    v.c[3] = s > 255 ? 255 : s < 1 ? 1 : (uint8_t)s;
                }
                if (t->wounds[0] | t->wounds[1]) v.c[3] = t->wounds[m->sv[q].p[2] >= 0] >> m->sv[q].bone[0] & 1 ? 128 : 0;
            }
            for (int j2 = 0; j2 < 3; j2++) { const float x = v.c[j2] * t->tint[j2]; v.c[j2] = x > 255 ? 255 : (uint8_t)x; }
            if (t->fade[3] == 0 && t->fade[0] < 1) v.c[3] = (uint8_t)(v.c[3] * t->fade[0]);
            if (t->fade[3] > 0) {
                float dist = 0;
                for (int i = 0; i < 4; i++) dist += (i < 3 ? v.p[i] * d.scale + d.origin[i] : 1) * d.world[i][2];
                float x = (dist - t->fade[2]) * t->fade[3];
                x = x < 0 ? 0 : x > 1 ? 1 : x;
                v.c[3] = (uint8_t)(v.c[3] * (t->fade[0] + (t->fade[1] - t->fade[0]) * x));
            }
            fwrite(&v, 16, 1, f);
        }
        v0 += m->vn; i0 += m->in;
    }
    fseek(f, at_px + px - 1, SEEK_SET); fputc(0, f);
    const int bad = ferror(f);
    LOG("DRAW: %s %s: %u draws, %u textures, blank %llu\n", dump_path, fclose(f) || bad ? "NOT WRITTEN" : "written", (unsigned)items, (unsigned)nt, (unsigned long long)hle_frame);
    free(known);
}

void scar_draw_memory(const char *path)
{
    FILE *f = fopen(path, "wb");
    const int bad = !f || fwrite(hle_ram, 1, HLE_RAM_SIZE, f) != HLE_RAM_SIZE;
    if ((f && fclose(f)) || bad) LOG("DRAW: cannot write %s\n", path);
}

void scar_draw_shot(void)
{
    static int shots;
#ifdef SCAR_TEST_SCRIPT
    enum { MOST = 400 };
#else
    enum { MOST = 12 };                                               /* they are large: the memory card */
#endif
    if (!scar_draw_on || dump_from || shots == MOST) return;
    shots++;
    snprintf(shot, sizeof shot, SCAR_SHOT_DIR "shot-%06llu", (unsigned long long)hle_frame);
    snprintf(dump_path, sizeof dump_path, "%s-scene.bin", shot);
    dump_from = hle_frame ? hle_frame : 1;
}

static void shot_rest(void)                                           /* the materials, a line a draw, and the memory they are in */
{
    char path[96];
    snprintf(path, sizeof path, "%s-draws.txt", shot);
    FILE *f = fopen(path, "w");
    if (f) {
        for (uint32_t k = 0; k < items; k++) {
            const ScarItem *t = item_nth(k);
            fprintf(f, "%u kind %d material %08x class %08x mesh %08x %u lit %d texture %08x palette %u blend %d cut %d clamp %d tint %.3f %.3f %.3f fade %.2f mixed %d %.2f\n", (unsigned)k, t->kind,
                    (unsigned)t->shader, t->shader ? (unsigned)gw(t->shader) : 0, (unsigned)t->mesh->addr, (unsigned)t->mesh->size, t->mesh->lit | t->mesh->skinned << 1,
                    t->tex ? (unsigned)t->tex->addr : 0, t->tex ? (unsigned)t->tex->pal_off : 0, t->blend, t->cut, t->clamp, t->tint[0], t->tint[1], t->tint[2], t->fade[3], t->mesh->mixed, t->mix);
        }
        fclose(f);
    }
    snprintf(path, sizeof path, "%s-memory.bin", shot);
    scar_draw_memory(path);
    shot[0] = 0;
    LOG("DRAW: shot done\n");
}

/* a thin frame around the map when the game draws none: light, with a dark edge */
static void map_frame(void)
{
    if (!scar_draw_hud || !map_seen || map_framed || !map_shown || !hud_on) return;
    r_scissor = 0;
    const float x0 = map_cut[0], x1 = map_cut[1] + 1, y0 = map_cut[2], y1 = map_cut[3] + 1;
    for (int ring = 0; ring < 2; ring++) {
        ScarItem *t = sheet(0);
        if (!t) return;
        ScarMesh *m = (ScarMesh *)t->mesh;
        ScarVertex *v = scar_be_alloc_frame(8 * sizeof *v);
        uint16_t *i = scar_be_alloc_frame(24 * sizeof *i);
        if (!v || !i) { items--; passings--; return; }
        const float in = ring ? 0 : 1.6f, out = ring ? 2 : 3;         /* the dark one first, wider */
        const uint8_t c = ring ? 104 : 6, a = ring ? 118 : 96;
        for (int k = 0; k < 8; k++) {
            const float e = k < 4 ? in : out, x = k & 1 ? x1 + e : x0 - e, y = k & 2 ? y1 + e : y0 - e;
            memset(&v[k], 0, sizeof v[k]);
            v[k].p[0] = (int16_t)((x / 320 - 1) * 16000); v[k].p[1] = (int16_t)((1 - y / 224) * 16000);
            v[k].c[0] = v[k].c[1] = v[k].c[2] = c; v[k].c[3] = a;
        }
        static const uint8_t side[4][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}};
        for (int k = 0; k < 4; k++) {
            const uint16_t p = side[k][0], q = side[k][1], six[6] = {p, q, (uint16_t)(p + 4), (uint16_t)(p + 4), q, (uint16_t)(q + 4)};
            memcpy(i + 6 * k, six, sizeof six);
        }
        m->v = v; m->i = i; m->vn = 8; m->in = 24; m->scale = 1 / 16000.0f;
        t->blend = 1;
        t->mask = 1;
        t->no_depth_write = 1;
    }
}

/* a setting the game has no screen for (scar_gyro.c): a row of squares at the top for a second and a half, the first n of them lit */
static int level_n, level_of;
static uint32_t level_until;
void scar_draw_level(int n, int of)
{
    level_n = n;
    level_of = of > 8 ? 8 : of;
    level_until = frame_no + 45;
}
static void level_row(void)
{
    if (!level_of || (int32_t)(level_until - frame_no) <= 0) return;
    r_scissor = 0;
    ScarItem *t = sheet(0);
    if (!t) return;
    ScarMesh *m = (ScarMesh *)t->mesh;
    ScarVertex *v = scar_be_alloc_frame(4 * (level_of + 1) * sizeof *v);
    uint16_t *i = scar_be_alloc_frame(6 * (level_of + 1) * sizeof *i);
    if (!v || !i) { items--; passings--; return; }
    const float wide = 14, step = 18, x0 = 320 - step * level_of / 2, y0 = 24;
    for (int k = 0; k <= level_of; k++) {                             /* 0: the dark plate behind them */
        const float a = k ? x0 + step * (k - 1) + 2 : x0 - 4, b = k ? a + wide : x0 + step * level_of + 4, c = k ? y0 : y0 - 6, d = k ? y0 + wide : y0 + wide + 6;
        const uint8_t light = !k ? 6 : k <= level_n ? 120 : 34;
        for (int e = 0; e < 4; e++) {
            ScarVertex *q = &v[4 * k + e];
            memset(q, 0, sizeof *q);
            q->p[0] = (int16_t)(((e & 1 ? b : a) / 320 - 1) * 16000); q->p[1] = (int16_t)((1 - (e & 2 ? d : c) / 224) * 16000);
            q->c[0] = q->c[1] = q->c[2] = light; q->c[3] = k ? 128 : 80;
        }
        const uint16_t p = (uint16_t)(4 * k), six[6] = {p, (uint16_t)(p + 1), (uint16_t)(p + 2), (uint16_t)(p + 2), (uint16_t)(p + 1), (uint16_t)(p + 3)};
        memcpy(i + 6 * k, six, sizeof six);
    }
    m->v = v; m->i = i; m->vn = 4 * (level_of + 1); m->in = 6 * (level_of + 1); m->scale = 1 / 16000.0f;
    t->blend = 1;
    t->mask = 1;
    t->no_depth_write = 1;
}

#ifdef SCAR_TEST_POP
/* PC only: SCAR_POP=file: every draw of every frame: what it is, where it lies in the picture (clip x / w, y / w, w, z / w), for tools that look for things that come and go */
static void pop_out(void)
{
    static FILE *f; static uint64_t from;
    if (!f) { const char *p = getenv("SCAR_POP"), *a = getenv("SCAR_POP_FROM"); if (!p || !(f = fopen(p, "wb"))) return; from = a ? strtoull(a, NULL, 10) : 0; }
    if (hle_frame < from) return;
    const uint32_t head[4] = {0xFFFFFFFFu, (uint32_t)hle_frame, items, frame_no};
    fwrite(head, 4, 4, f);
    for (uint32_t k = 0; k < items; k++) {
        const ScarItem *t = item_nth(k);
        const ScarMesh *m = t->mesh;
        struct { uint32_t mesh, tex, shader, sum; uint8_t kind, blend, cut, mask, on_top, lit, skinned, shadow; float lo[4], hi[4], pos[3], ball; uint32_t in; float fade0, tint, light[5], limit, mix; } o;
        memset(&o, 0, sizeof o);
        o.mesh = m->addr; o.tex = t->tex ? t->tex->addr : 0; o.shader = t->shader; o.sum = t->tex ? t->tex->sum : 0;
        o.kind = t->kind; o.blend = t->blend; o.cut = t->cut; o.mask = t->mask; o.on_top = t->on_top; o.lit = m->lit; o.skinned = m->skinned; o.shadow = t->shadow;
        o.limit = t->limit; o.mix = t->mix;
        if (m->lit || m->skinned) for (int j = 0; j < 5; j++) o.light[j] = now->light[t->light][3 + j][0] + now->light[t->light][3 + j][1] + now->light[t->light][3 + j][2];
        o.in = m->in; o.fade0 = t->fade[0]; o.tint = t->tint[0];
        memcpy(o.pos, t->cam[3], 12);
        for (int j = 0; j < 4; j++) { o.lo[j] = 1e30f; o.hi[j] = -1e30f; }
        float c[4][4];
        mul(c, t->cam, t->clip);
        const uint32_t step = m->vn > 256 ? m->vn / 128 : 1;
        for (uint32_t q = 0; q < m->vn && !m->skinned; q += step) {
            const int16_t *p = m->sv ? m->sv[q].p : m->v[q].p;
            float x[4];
            for (int j = 0; j < 4; j++) x[j] = c[3][j] + (p[0] * m->scale + m->origin[0]) * c[0][j] + (p[1] * m->scale + m->origin[1]) * c[1][j] + (p[2] * m->scale + m->origin[2]) * c[2][j];
            const float v[4] = {x[0] / x[3], x[1] / x[3], x[3], x[2] / x[3]};
            for (int j = x[3] > 0.05f ? 0 : 2; j < (x[3] > 0.05f ? 4 : 3); j++) { if (v[j] < o.lo[j]) o.lo[j] = v[j]; if (v[j] > o.hi[j]) o.hi[j] = v[j]; }
        }
        fwrite(&o, sizeof o, 1, f);
    }
}
#endif
/* the water around the city: a few triangles of hundreds of metres whose points have colours of their own. The PS2 lays colours over a triangle straight across the
   picture, a GPU goes by the distance: near the camera the water came out as dark as the point under it. Here such a triangle is clipped as VU1 does it (to 1024
   points around the picture's middle) and cut into small ones that carry the PS2's colours at their corners */
#define EVEN 10                        /* rows of a triangle */
typedef struct { float x, y, z, w, a[9]; } Corner;                    /* in the picture; a: place, u v, colour */
static uint32_t clipped(Corner *p, uint32_t n)
{
    static const float edge[5][4] = {{1, 0, 0, 3.2f}, {-1, 0, 0, 3.2f}, {0, 1, 0, 4.57f}, {0, -1, 0, 4.57f}, {0, 0, 1, 0}};
    Corner q[12];
    for (int e = 0; e < 5 && n; e++) {
        uint32_t to = 0;
        for (uint32_t k = 0; k < n; k++) {
            const Corner *a = &p[k], *b = &p[k + 1 == n ? 0 : k + 1];
            const float da = a->x * edge[e][0] + a->y * edge[e][1] + a->z * edge[e][2] + a->w * edge[e][3], db = b->x * edge[e][0] + b->y * edge[e][1] + b->z * edge[e][2] + b->w * edge[e][3];
            if (da >= 0) q[to++] = *a;
            if ((da >= 0) == (db >= 0)) continue;
            const float t = da / (da - db), *f = &a->x, *g = &b->x;
            float *o = &q[to++].x;
            for (int j = 0; j < 13; j++) o[j] = f[j] + (g[j] - f[j]) * t;
        }
        n = to;
        memcpy(p, q, n * sizeof *p);
    }
    return n;
}
static void even_colours(ScarItem *t)
{
    const ScarMesh *m = t->mesh;
    if (t->blend != 1 || !m || !m->v || m->lit || m->skinned || m->mixed || t->on_top || t->shadow || t->shine || t->sea || t->rage || t->flare || !t->tex || m->in > 300
        || !(m->bounds[3] - m->bounds[0] > 400 || m->bounds[5] - m->bounds[2] > 400) || !(m->bounds[3] >= m->bounds[0]) || passings == sizeof now->passing / sizeof *now->passing) return;
    static Corner all[1024];                                          /* triangles in the picture, three corners each */
    uint32_t n = 0;
    int far_apart = 0;
    float o[4][4];
    mul(o, (const float (*)[4])t->cam, t->clip);
    for (uint32_t k = 0; k + 2 < m->in; k += 3) {
        Corner p[12];
        for (int e = 0; e < 3; e++) {
            const ScarVertex *v = &m->v[m->i[k + e]];
            float *c = &p[e].x, x[3];
            for (int j = 0; j < 3; j++) { p[e].a[j] = v->p[j]; x[j] = v->p[j] * m->scale + m->origin[j]; }
            for (int j = 0; j < 4; j++) c[j] = x[0] * o[0][j] + x[1] * o[1][j] + x[2] * o[2][j] + o[3][j];
            for (int j = 0; j < 2; j++) p[e].a[3 + j] = v->uv[j];
            for (int j = 0; j < 4; j++) p[e].a[5 + j] = v->c[j];
        }
        /* most are wholly on one side of an edge, or inside them all */
        int in = 31, gone = 31;
        for (int e = 0; e < 3; e++) {
            const float w = 3.2f * p[e].w, h = 4.57f * p[e].w;
            const int a = (p[e].x + w >= 0) | (w - p[e].x >= 0) << 1 | (p[e].y + h >= 0) << 2 | (h - p[e].y >= 0) << 3 | (p[e].z >= 0) << 4;
            in &= a; gone &= ~a;
        }
        if (gone) continue;
        const uint32_t c = in == 31 ? 3 : clipped(p, 3);
        for (uint32_t e = 1; e + 1 < c; e++) {
            const Corner f[3] = {p[0], p[e], p[e + 1]};
            int out = 15;
            for (int j = 0; j < 3; j++) out &= (f[j].x > 1.4f * f[j].w) | (f[j].x < -1.4f * f[j].w) << 1 | (f[j].y > f[j].w) << 2 | (f[j].y < -f[j].w) << 3;
            if (out || n + 3 > sizeof all / sizeof *all) continue;
            memcpy(&all[n], f, sizeof f);
            n += 3;
            const float lo = fminf(f[0].w, fminf(f[1].w, f[2].w)), hi = fmaxf(f[0].w, fmaxf(f[1].w, f[2].w));
            if (hi > 1.5f * lo) far_apart = 1;
        }
    }
    if (!n || !far_apart) return;
    enum { POINTS = (EVEN + 1) * (EVEN + 2) / 2, TURNS = 3 * EVEN * EVEN };
    ScarVertex *v = scar_be_alloc_frame(n / 3 * POINTS * sizeof *v);
    uint16_t *i = scar_be_alloc_frame(n / 3 * TURNS * sizeof *i);
    if (!v || !i) return;
    ScarMesh *to = &now->passing[passings++];
    *to = *m;
    to->v = v; to->i = i; to->vn = to->in = 0;
    memset(to->room, 0, sizeof to->room);
    /* the same for every triangle: how much of each corner a point has, and the turns */
    static float part[POINTS][3];
    static uint16_t turn[(TURNS + 7) & ~7];
    if (!part[0][0]) for (int r = 0, at = 0, q = 0; r <= EVEN; r++) for (int s = 0; s <= r; s++, at++) {
        part[at][0] = 1 - (float)r / EVEN; part[at][1] = (float)(r - s) / EVEN; part[at][2] = (float)s / EVEN;
        if (r == EVEN) continue;
        const int below = at + r + 1, six[6] = {at, below, below + 1, at, below + 1, at + 1};
        for (int e = 0; e < (s < r ? 6 : 3); e++) turn[q++] = (uint16_t)six[e];
    }
    for (uint32_t k = 0; k < n; k += 3) {
        const Corner *f = &all[k];
        const float by[3] = {1 / fmaxf(f[0].w, 1e-3f), 1 / fmaxf(f[1].w, 1e-3f), 1 / fmaxf(f[2].w, 1e-3f)};
        const uint32_t first = to->vn;
#ifdef __ARM_NEON
        /* four at a time; adding 1.5 * 2^23 rounds to the nearest (lrintf() cut instead: the game's thread rounds as the PS2 does) */
        float32x4_t place[3], more[3], colour[3];
        const float32x4_t round = vdupq_n_f32(12582912.0f), half = vdupq_n_f32(0.5f);
        for (int e = 0; e < 3; e++) {
            const float rest[4] = {f[e].a[4] * by[e], by[e], 0, 0};
            place[e] = vmulq_n_f32(vld1q_f32(f[e].a), by[e]); more[e] = vld1q_f32(rest); colour[e] = vld1q_f32(f[e].a + 5);
        }
        for (int q = 0; q < POINTS; q++) {
            const float *g = part[q];
            const float32x4_t p = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(place[0], g[0]), place[1], g[1]), place[2], g[2]);
            const float32x4_t m = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(more[0], g[0]), more[1], g[1]), more[2], g[2]);
            const float32x4_t c = vaddq_f32(vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(colour[0], g[0]), colour[1], g[1]), colour[2], g[2]), half);
            const float w = 1 / vgetq_lane_f32(m, 1);
            const int16x4_t a = vmovn_s32(vsubq_s32(vreinterpretq_s32_f32(vaddq_f32(vmulq_n_f32(p, w), round)), vreinterpretq_s32_f32(round)));
            const int16x4_t b = vmovn_s32(vsubq_s32(vreinterpretq_s32_f32(vaddq_f32(vmulq_n_f32(m, w), round)), vreinterpretq_s32_f32(round)));
            const uint16x4_t d = vmovn_u32(vcvtq_u32_f32(c));
            ScarVertex *z = &v[to->vn++];
            int16_t xyz[4], v_[4];
            vst1_s16(xyz, a); vst1_s16(v_, b);
            z->p[0] = xyz[0]; z->p[1] = xyz[1]; z->p[2] = xyz[2]; z->p[3] = 0; z->uv[0] = xyz[3]; z->uv[1] = v_[0];
            const uint32_t four = vget_lane_u32(vreinterpret_u32_u8(vmovn_u16(vcombine_u16(d, d))), 0);
            memcpy(z->c, &four, 4);
        }
        const uint16x8_t base = vdupq_n_u16((uint16_t)first);
        uint16_t *put = i + to->in;
        for (int q = 0; q < TURNS / 4 * 4; q += 4) vst1_u16(put + q, vadd_u16(vld1_u16(turn + q), vget_low_u16(base)));
        for (int q = TURNS / 4 * 4; q < TURNS; q++) put[q] = (uint16_t)(turn[q] + first);
#else
        for (int q = 0; q < POINTS; q++) {
            const float *part_ = part[q], g[3] = {part_[0], part_[1], part_[2]}, w = g[0] * by[0] + g[1] * by[1] + g[2] * by[2];
            ScarVertex z;
            float a[9];
            for (int j = 0; j < 5; j++) a[j] = (g[0] * by[0] * f[0].a[j] + g[1] * by[1] * f[1].a[j] + g[2] * by[2] * f[2].a[j]) / w;
            for (int j = 5; j < 9; j++) a[j] = g[0] * f[0].a[j] + g[1] * f[1].a[j] + g[2] * f[2].a[j] + 0.5f;
            for (int j = 0; j < 3; j++) z.p[j] = (int16_t)(a[j] < 0 ? a[j] - 0.5f : a[j] + 0.5f);
            z.p[3] = 0;
            for (int j = 0; j < 2; j++) z.uv[j] = (int16_t)(a[3 + j] < 0 ? a[3 + j] - 0.5f : a[3 + j] + 0.5f);
            for (int j = 0; j < 4; j++) z.c[j] = (uint8_t)a[5 + j];
            v[to->vn++] = z;
        }
        for (int q = 0; q < TURNS; q++) i[to->in + q] = (uint16_t)(turn[q] + first);
#endif
        to->in += TURNS;
    }
    t->mesh = to;
    st.even++;
}

#ifdef SCAR_BESIDE
/* ------------------------------------------------------------------ a picture's two halves (scar_beside.c)
   Both hands start with the same idea of the registers. When the second half begins, its hand forgets what it was given on the way there (the first has that);
   at the end its list goes behind the first's, and what it knows of the registers is what the next picture starts with */
#define LEFT(X) X(r_alpha) X(r_test) X(r_zbuf) X(r_frame) X(r_scissor) X(r_full) X(r_clamp) X(wiped) X(wiped_in) X(shine_next) X(texa) X(room_shade) X(shine_on) X(shine) X(ground) X(hud_on) X(r_clear) X(r_colour) \
    X(last_mark) X(use_known) X(known_k) X(map_cut) X(map_seen) X(map_framed) X(copies) X(copy) X(copy_shade) X(vu_bones) X(loose) X(loose_kind) X(loose_ok) X(loose_light) X(loose_person) \
    X(world_light) X(world_known) X(flare_tex) X(flare_most) X(volumes) X(volume_on) X(volume)
#define ONE(name) __typeof__(name) name##_;
struct Left { LEFT(ONE) };
#undef ONE
BOTH(uint64_t left[(sizeof(struct Left) + 7) / 8], left);
/* The lights of the scenery that the copies of 004f7fa0 are drawn with are those of the last thing before them. When the second hand draws them that thing is the first's, at the
   same moment: it takes the ones of the picture before. [0] what the first hand says in this picture, [1] in the last */
BOTH(struct { float light[8][4]; int known; } before_copies[2], before_copies);
void scar_draw_lit_before(int from_before)                        /* 004f7fa0 begins. 1: the second hand's */
{
    if (from_before) { if (before_copies[1].known) { memcpy(world_light, before_copies[1].light, sizeof world_light); world_known = 1; } }
    else { memcpy(before_copies[0].light, world_light, sizeof world_light); before_copies[0].known = world_known; }
}
typedef struct { ScarItem **behind, *sky; uint32_t *front; float (*light)[8][4], (*bones)[SCAR_BONES * 3][4]; uint32_t *items, *skies; int *sea_seen, *rage_seen, *flares; uint64_t *st; StateOf *state_of; const uint16_t *learnt; uint32_t *learnts; } Given;
void scar_draw_left(int take)
{
    struct Left *const to = (struct Left *)(void *)left;
#define ONE(name) if (take) memcpy(&name, &to->name##_, sizeof name); else memcpy(&to->name##_, &name, sizeof name);
    LEFT(ONE)
#undef ONE
}
#ifdef SCAR_DRAW_B
static void none(void)
{
    items = lights = passings = skins = clips = skies = 0;
    sea_seen = rage_seen = flares = 0;
    memset(clip_from, 255, sizeof clip_from);
    volume_n = 0; runs = 0;
}
void scar_draw_half(int begun)                                /* 0: a new picture, 1: the second half begins */
{
    if (!begun) { now = now == lists ? lists + 1 : lists; scar_draw_left(1); }
    none();
    wiped = 0; wiped_in = 0;                                  /* (the sheet at the start of the picture: the first hand's scenery came after it) */
    earlier = begun != 0;
}
void scar_draw_given(void *to_)
{
    Given *const to = to_;
    if (volumes | volume_n | volume_on) shade_people();
    lines_aside();
    const int light = TOLD(light, to->light), bone = TOLD(bones, to->bones);
    *to->front = *to->items;                                  /* (its flares are told apart by number: few) */
    *to->behind = now->item;
    if (items > ITEMS - *to->items) { st.lost += items - (ITEMS - *to->items); items = ITEMS - *to->items; }
    *to->items += items;
    for (uint32_t k = 0; k < items; k++) {
        ScarItem *const t = &now->item[k];
        t->light += light;
        t->bones += bone;
        if (t->flare) t->flare_k += (uint8_t)*to->flares;
    }
    for (uint32_t k = 0; k < skies && *to->skies < SCAR_SKY_ITEMS; k++) { ScarItem *const t = &to->sky[(*to->skies)++]; *t = now->sky[k]; t->light += light; t->bones += bone; }
    *to->sea_seen |= sea_seen; *to->rage_seen |= rage_seen; *to->flares += flares;
    for (uint32_t k = 0; k < sizeof st / 8; k++) to->st[k] += ((uint64_t *)(void *)&st)[k];
    memset(&st, 0, sizeof st);
    for (uint32_t k = 0; k < *to->learnts; k++) state_of[to->learnt[k]] = to->state_of[to->learnt[k]];
    for (uint32_t k = 0; k < learnts; k++) to->state_of[learnt[k]] = state_of[learnt[k]];      /* (both looked at it: the later one) */
    learnts = *to->learnts = 0;
    scar_draw_left(0);
}
#else
void scar_draw_given_b(void *to);
void scar_draw_join(void)
{
    if (volumes | volume_n | volume_on) shade_people();
    Given to = {&behind, now->sky, &front, now->light, now->bones, &items, &skies, &sea_seen, &rage_seen, &flares, (uint64_t *)(void *)&st, state_of, learnt, &learnts};
    scar_draw_given_b(&to);
    scar_draw_left(1);
    before_copies[1] = before_copies[0];
}
#endif
#endif

#ifndef SCAR_DRAW_B
#ifdef SCAR_TEST_HASH
static uint64_t fnv(uint64_t h, const void *p, size_t n) { const uint8_t *b = p; for (size_t k = 0; k < n; k++) h = (h ^ b[k]) * 0x100000001B3ull; return h; }
static void hash_out(const char *to)
{
    static FILE *f; static int no;
    if (to) { if (f) fclose(f); f = NULL; no = 0; }
    if (!f && !no) { const char *p = getenv("SCAR_HASH"); if (to) p = to; if (!p || !(f = fopen(p, to ? "a" : "w"))) no = 1; }
    if (no) return;
    const int full = to || getenv("SCAR_HASH_FULL") && frame_no % (unsigned)atoi(getenv("SCAR_HASH_FULL")) == 0;
    uint64_t all = 0xCBF29CE484222325ull, sh = all; uint32_t nsh = 0, vsh = 0, ish = 0;
    for (uint32_t k = 0; k < items; k++) {
        ScarItem t; memcpy(&t, item_nth(k), sizeof t);
        const ScarMesh *m = t.mesh;
        uint64_t h = 0xCBF29CE484222325ull;
        if (t.clip) h = fnv(h, t.clip, 64);
        if (t.tex) { h = fnv(h, &t.tex->addr, 4); h = fnv(h, &t.tex->sum, 4); }
        if (m) {
            h = fnv(h, &m->addr, 4); h = fnv(h, &m->in, 4); h = fnv(h, m->origin, 12); h = fnv(h, &m->scale, 4); h = fnv(h, &m->uv_scale, 4);
            if (!m->addr) for (uint32_t q = 0; q < m->in; q++) if (m->v) h = fnv(h, &m->v[m->i[q]], sizeof *m->v);
            if (m->lit) h = fnv(h, now->light[t.light], sizeof now->light[0]);
            if (m->skinned) h = fnv(h, now->bones[t.bones], sizeof now->bones[0]);
        }
        const float *rows[3] = {&t.cam[0][0], t.tint, &t.mix};
        h = fnv(h, rows[0], 64); h = fnv(h, rows[1], 12); h = fnv(h, t.fade, 16); h = fnv(h, rows[2], 4);
        h = fnv(h, &t.blend, 13); if (t.scissored) h = fnv(h, t.scissor, 8); h = fnv(h, &t.limit, 8); h = fnv(h, &t.shine, 1); h = fnv(h, t.wounds, 8); h = fnv(h, &t.shader, 4); h = fnv(h, &t.kind, 4);
        all = fnv(all, &h, 8);
        if (t.shadow == 1) { sh = fnv(sh, &h, 8); nsh++; if (!m->addr) { vsh += m->vn; ish += m->in; } }
        if (full) fprintf(f, "  item %016llx kind=%d shadow=%d mesh=%x in=%u scale=%g tex=%x shader=%x clip=%x cam=%x tint=%g,%g,%g fade=%g,%g,%g,%g mix=%g blend=%d,%d,%d,%d,%d,%d,%d limit=%g fix=%g light=%x bones=%x sc=%d\n", (unsigned long long)h, t.kind, t.shadow, m ? m->addr : 0, m ? m->in : 0, m ? m->scale : 0,
            t.tex ? t.tex->addr : 0, t.shader, t.clip ? (unsigned)fnv(1, t.clip, 64) : 0, (unsigned)fnv(1, t.cam, 64), t.tint[0], t.tint[1], t.tint[2], t.fade[0], t.fade[1], t.fade[2], t.fade[3], t.mix, t.blend, t.cut, t.no_depth_write, t.on_top, t.glass, t.edges, t.mask, t.limit, t.fix,
            m && m->lit ? (unsigned)fnv(1, now->light[t.light], sizeof now->light[0]) : 0, m && m->skinned ? (unsigned)fnv(1, now->bones[t.bones], sizeof now->bones[0]) : 0, t.scissored ? t.scissor[0] * 1000 + t.scissor[2] : -1);
        if (full && getenv("SCAR_CAM")) { fprintf(f, "  cam"); for (int j = 0; j < 16; j++) fprintf(f, " %.9g", t.cam[j / 4][j % 4]); if (m && m->lit) for (int j = 0; j < 32; j++) fprintf(f, " %.6g", now->light[t.light][j / 4][j % 4]); fprintf(f, "\n"); }
    }
    fprintf(f, "%u blank %llu items %u %016llx shadows %u %016llx | v %u i %u\n", frame_no, (unsigned long long)hle_frame, items, (unsigned long long)all, nsh, (unsigned long long)sh, vsh, ish);
}
#endif
#ifdef SCAR_TEST_HASH
void scar_draw_pair(const char *to) { if (volumes | volume_n | volume_on) shade_people(); lines_aside(); hash_out(to); fflush(NULL); }      /* SCAR_PAIR (scar_beside.c) */
#endif
/* The list's last touches. scar_draw_frame() does them if nobody did: with --beside the second hand has time for it while the first looks at what is seen, which draws nothing */
static int complete;
void scar_draw_complete(void)
{
    if (!scar_draw_on || complete) return;
    if (volumes | volume_n | volume_on) shade_people();
    lines_aside();
    map_frame();
    level_row();
    for (uint32_t q = 0; q < items && scar_draw_even; q++) {
        if (q + 8 < items) ahead(&item_nth(q + 8)->blend);
        if (item_nth(q)->blend == 1 && item_nth(q)->kind == 0) even_colours(item_nth(q));
    }
    complete = 1;
}
void scar_draw_frame(void)
{
    if (!scar_draw_on) return;
    scar_draw_complete();
    complete = 0;
#ifdef SCAR_TEST_POP
    pop_out();
#endif
#ifdef SCAR_TEST_HASH
    if (!getenv("SCAR_PAIR")) hash_out(NULL);
#endif
    static uint64_t armed;
    static char seen_at[80];
    static int pictures;                                              /* the frame of the shot and the two after it, as the GPU made them */
    if (armed) { if (items) dump(); if (shot[0]) { memcpy(seen_at, shot, sizeof shot); pictures = 3; shot_rest(); } dump_from = armed = 0; }
    else if (dump_from && hle_frame >= dump_from) armed = 1;          /* the frame that starts now */
    scar_be_behind = behind; scar_be_front = front;
    scar_be_frame(now->item, items, now->sky, skies, (const float(*)[8][4])now->light, (const float(*)[SCAR_BONES * 3][4])now->bones);
    if (pictures) {
        char path[96];
        snprintf(path, sizeof path, "%s-gpu%d.bmp", seen_at, 4 - pictures--);
        scar_be_picture(path);
    }
    now = now == lists ? lists + 1 : lists;
    front = ~0u;
    st.frames++;
    st.items += items;
    if (st.frames % 512 == 0)                                         /* the report at the end is not written when the game is closed from the system's screen */
        LOG("DRAW now: frame %llu, %u draws; free: textures %u%%, meshes %u%%; since the start: %llu lost, %llu given up, no room in %llu frames, emptied %llu times, %llu volumes of shadow; %u meshes and %u textures known, %llu forgotten\n",
            (unsigned long long)st.frames, (unsigned)items, scar_be_room(1), scar_be_room(0), (unsigned long long)st.lost, (unsigned long long)st.dropped, (unsigned long long)st.tight,
            (unsigned long long)st.resets, (unsigned long long)st.volumes, (unsigned)meshes, (unsigned)textures, (unsigned long long)st.forgotten), scar_be_faults();
    wiped = shine_on = shine_next = flares = 0;
    hud_look();
    wide_look();
    items = lights = passings = skins = clips = skies = 0;
    sea_seen = rage_seen = 0;
    memset(clip_from, 255, sizeof clip_from);
    if (timing && ++spent_n == 16) { LOG("DRAW time (16 frames, one in 64): taking the game's draws %.2f ms\n", spent * 1000 / 16); spent = 0; spent_n = 0; }
    frame_no++;
    timing = (frame_no & 63) == 63;
    make_room();
    forget();
    if (full) {
        full = no_room = 0;
        st.resets++;
        scar_be_reset();
        memset(mesh, 0, sizeof mesh);
        memset(tex, 0, sizeof tex);
        meshes = textures = 0;
    }
}

void scar_draw_work(uint64_t *m, uint64_t *t) { *m = st.made; *t = st.made_tex; }
void scar_draw_report(void)
{
    if (!scar_draw_on) return;
#define U(x) (unsigned long long)st.x
    LOG("DRAW: %llu parts of vehicles; %llu shines of streets too far to be seen; depth cleared within a frame %llu times; blood on clothes %llu times; volumes of shadow %llu; second layers of ground %llu; the sea %llu times; the blind rage %llu; soft edges of near leaves %llu; strips of surf %llu; light 0's share laid down by itself %llu\n", (unsigned long long)st.cars, (unsigned long long)st.shine, (unsigned long long)st.wipes, (unsigned long long)st.blood, (unsigned long long)st.volumes, (unsigned long long)st.layers, (unsigned long long)st.seas, (unsigned long long)st.rages, (unsigned long long)st.soft, (unsigned long long)st.put_back, (unsigned long long)st.left);
    LOG("DRAW: %llu frames, %llu draws; %llu meshes made (%llu again), %llu textures; %llu loose batches; %llu skinned draws, %llu lost, memory emptied %llu times, %llu things given up for others, no room in %llu frames; %llu of %llu pieces of the chain not sent, %llu draws of the scenery not built (%llu states wrong)\n",
        U(frames), U(items), U(made), U(made_again), U(made_tex), U(loose), U(skinned), U(lost), U(resets), U(dropped), U(tight), U(unsent), U(sends), U(known), U(wrong));
    for (int k = 0; k < 16; k++) if (odd_kind[k]) LOG("DRAW not known: loose kind %d, %u pieces\n", k, (unsigned)odd_kind[k]);
    LOG("DRAW: %llu textures not sent to the GS\n", (unsigned long long)n_marks);
    LOG("DRAW not known: blending %llu, alpha test %llu, meshes %llu, textures %llu, projections %llu, loose %llu\n", U(odd_blend), U(odd_test), U(odd_mesh), U(odd_tex), U(odd_lens), U(odd_loose));
#undef U
    scar_be_report();
}

#ifndef __vita__
/* ------------------------------------------------------------------ no GPU: the same work without a picture */
static struct Block { struct Block *next; } *frame_blocks;
#ifdef SCAR_BESIDE
static char frame_held;
#define FRAME_LOCK do { while (__atomic_test_and_set(&frame_held, __ATOMIC_ACQUIRE)) scar_beside_rest(); } while (0)
#define FRAME_UNLOCK __atomic_clear(&frame_held, __ATOMIC_RELEASE)
#else
#define FRAME_LOCK ((void)0)
#define FRAME_UNLOCK ((void)0)
#endif
static size_t frame_used, frame_most;  /* as much as the Vita has, no more */
static unsigned frame_short;
static ScarPool pool[2];
static uint8_t *arena[2];
static uint32_t pool_frame;
static void start(void) { scar_pool_start(&pool[0], SCAR_MAIN_BYTES); scar_pool_start(&pool[1], SCAR_VIDEO_BYTES); }
void *scar_be_alloc(int video, size_t n)
{
    video = video != 0;
    if (!arena[0]) {
        for (int k = 0; k < 2; k++) if (!(arena[k] = malloc((k ? SCAR_VIDEO_BYTES : SCAR_MAIN_BYTES) + 64))) hle_die(NULL, "no memory for the drawing");
        start();
    }
    const size_t at = scar_pool_take(&pool[video], n);
    return at == SCAR_POOL_NONE ? NULL : (uint8_t *)(((uintptr_t)arena[video] + 63) & ~(uintptr_t)63) + at;
}
void scar_be_free(int video, void *p, size_t n)
{
    video = video != 0;
    scar_pool_give(&pool[video], (size_t)((uintptr_t)p - (((uintptr_t)arena[video] + 63) & ~(uintptr_t)63)), n, pool_frame);
}
unsigned scar_be_room(int video) { return arena[0] ? (unsigned)((uint64_t)pool[video != 0].left * 100 / pool[video != 0].cap) : 100; }
void *scar_be_alloc_frame(size_t n)
{
    n = (n + 63) & ~(size_t)63;
    struct Block *b = malloc(n + 128);
    if (!b) return NULL;
    FRAME_LOCK;
    if (frame_used + n > SCAR_FRAME_BYTES) { frame_short++; FRAME_UNLOCK; free(b); return NULL; }
    frame_used += n;
    if (frame_used > frame_most) frame_most = frame_used;
    b->next = frame_blocks;
    frame_blocks = b;
    FRAME_UNLOCK;
    return (void *)(((uintptr_t)(b + 1) + 63) & ~(uintptr_t)63);
}
void scar_be_reset(void) { if (arena[0]) start(); }
void scar_be_wait(void) {}
const ScarItem *scar_be_behind;
uint32_t scar_be_front = ~0u;
void scar_be_blank(void) {}
int scar_be_thread, scar_be_parts, scar_be_cuts = 7, scar_be_half;
void scar_be_texture(ScarTexture *t) { if (t->levels > 1) scar_draw_smaller(t); }
void scar_be_frame(const ScarItem *i, uint32_t n, const ScarItem *sky, uint32_t sky_n, const float (*l)[8][4], const float (*b)[SCAR_BONES * 3][4])
{
    (void)i; (void)n; (void)sky; (void)sky_n; (void)l; (void)b;
    while (frame_blocks) { struct Block *q = frame_blocks; frame_blocks = q->next; free(q); }
    frame_used = 0;
    pool_frame++;
    if (arena[0]) for (int k = 0; k < 2; k++) scar_pool_frame(&pool[k], pool_frame);
}
void scar_be_faults(void) {}
void scar_be_picture(const char *path) { (void)path; }
void scar_be_report(void) { LOG("DRAW: no GPU here; most memory: textures %u KB, meshes %u KB, one frame's %u KB; no room in a frame's %u times\n", (unsigned)((pool[1].cap - pool[1].low) >> 10), (unsigned)((pool[0].cap - pool[0].low) >> 10), (unsigned)(frame_most >> 10), frame_short); }
#endif

#endif                                                        /* not SCAR_DRAW_B */
