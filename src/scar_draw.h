/* scar_draw.h - the game's Pure3D draws, taken where it asks for them (scar_p3d.c) and drawn without the PS2's graphics chips.
 *
 * Each mesh and texture is converted once and kept; a frame is a list of them with matrices and state. The formats are those
 * read by tools/read_p3d.py. Not drawn yet: shadows, screen effects.
 *
 *  --native 1         on (default 0)
 *  --native-skip 0    the game's DMA chain still goes to the models of the chips; 1 (default): only what the game waits for
 *  --native-skip 2    as 1, but the scenery's draws are built all the same and the remembered states are checked against them
 *  --native-rage 0    the blind rage leaves the picture as it is
 *  --native-dump N    writes the first frame from vertical blank N on as room_c.bin, tools/make_room.py's format (own PC only)
 *
 * The back end (scar_draw_gxm.c on the Vita; elsewhere plain memory and nothing drawn) owns the memory and the picture. */
#ifndef SCAR_DRAW_H
#define SCAR_DRAW_H

#include <stddef.h>
#include <stdint.h>

typedef struct { int16_t p[4], uv[2]; uint8_t c[4]; } ScarVertex;         /* c: colour, 128 = 1; lit meshes: the normal, s8 */
typedef struct { int16_t p[4], uv[2]; int8_t n[4]; uint8_t bone[4], weight[4]; } ScarSkinVertex;     /* weights: 255 = 1; mixed meshes: the colours of day and night; n[3]: light 0 there, less 1 */

#define SCAR_BONES 32                  /* a skinned draw's: the space of VU1 from 0x380 on. People have 24, the tiger 29; vs_skin says 96 = 3 x this */

typedef struct {
    uint32_t addr, size, sum, head;    /* the game's block it was made from */
    uint32_t vn, in;                   /* in 0: nothing to draw */
    ScarVertex *v;
    ScarSkinVertex *sv;                /* skinned or mixed: instead of v */
    uint16_t *i;
    float scale, uv_scale, normal_scale, origin[3];
    uint32_t seen, used;               /* what the block's sum was the last time it was not sum; the last frame it was drawn in */
    uint32_t bone_base;                /* skinned: the VU1 address of bone 0 */
    uint8_t lit, skinned, bad, floats;        /* skinned ones are lit too */
    uint8_t calm;                      /* looks in a row that found the block as it was */
    float bounds[6];                   /* boxes of its batches' spheres together: lowest x y z, highest x y z */
    uint32_t wounds[2];                /* skinned: the bones that lead vertices behind their middle (z < 0), and before it: a bit each */
    uint8_t mixed;                     /* lit, colour = night + (day x light - night) x the item's mix; 1: has only the day's colour (mix 1); 2: both */
    uint8_t layered;                   /* two textures, one over the other: this has the s t of the first, or (UPPER in addr) of the second */
    uint32_t room[2];                  /* what its vertices and indices took of the back end's memory; 0: a frame's own, or none */
} ScarMesh;

typedef struct {
    uint32_t addr, sum;
    uint16_t w, h;
    uint8_t *px;                       /* 8 bits a pixel */
    uint32_t *pal;                     /* 256 x RGBA, alpha 128 = 1 */
    uint32_t pal_off;                  /* which of its palettes, in blocks of 256 bytes from the first (clothes of other colours) */
    uint32_t gpu[4];                   /* the back end's own (a SceGxmTexture) */
    uint32_t room, used;               /* what px took (the palette: 1024 when there is one); the last frame it was asked for in */
    uint8_t bad;
    uint8_t levels;                    /* how many sizes there is room for behind px (1: only the full one); made by scar_draw_smaller, on another core */
    uint8_t holes;                     /* leaves, fences: much of it lets through in part. Known once the smaller sizes are made */
} ScarTexture;

/* the sea: pure3d::ps2OceanRenderer's rows for its VU1 program (0x342), as the game leaves them in its block; row r of them is VU1's 10 + r.
     1 .. 4 world (less the eye) to clip, 5, 6 the picture's middle and size; 7 .. 10 camera to world; 11, 12 the picture's edges on the near and on the far plane;
     13 first column and line, 15.xy where the picture starts, 16 a step; 17 mirror's strength by the angle, .y the sea's height, .z, .w the time; 18 colour, alpha
     19.y the foam's size, .zw where the mirror starts to cover all, and where it does; 28 foam by height: from, 1 / range, .w how much
     30 + 8 k .. 37 + 8 k: waves 4 k .. 4 k + 3: height, x and z of the wave's number, of its sway, its speed, twice the shortest step.., slope
     89 strength and power of light 0's shine, 90 its direction, 91 the eye
   Lines run over the picture from the horizon to its lower edge: each point is looked up on the level sea, then moved by the waves that are long enough for the
   distance to the line before. Here the columns go on to the sides of the wide picture. */
#define SCAR_SEA_ROWS 92
#define SCAR_SEA_LEFT 7                /* columns before the 4:3 picture's 40, and after */
typedef struct {
    float row[SCAR_SEA_ROWS][4];
    float base[2];                     /* taken from x and z before they become the foam's u and v: whole turns of the texture */
} ScarSea;
#define SCAR_SKY_SIZE 128              /* the sky as the sea mirrors it: a square picture, seen straight up */
#define SCAR_SKY_ITEMS 24

/* the blind rage: the picture is made again from itself. soft: it at half its size and back; L and A: two mixtures of soft's red, green and blue
     G = A + (the picture's green - A) x SCAR_RAGE_SHARP;   out = (tone + slope x L + soft x glow - (dark - fall x G, not under 0)) x 255 / 128
   All from 0 to 1 */
typedef struct { float tone[3], glow, slope[3], dark, fall; } ScarRage;
#define SCAR_RAGE_SHARP (75 / 128.0f)

#define SCAR_FLARES 8                  /* a frame's */
typedef struct {
    const ScarMesh *mesh;
    const ScarTexture *tex;            /* NULL: none */
    uint8_t blend, cut, no_depth_write, on_top, glass;    /* on_top: no depth test; blend: 0 opaque, 1 by alpha, 2 added, 3 subtracted by alpha, 4 subtracted,
                                          5 added times the alpha the picture has there, 6 a shadow of the scenery: the picture times 1 - v, its alpha less v (v: alpha x fix) */
    uint8_t edges;                     /* the alpha under which the GS paints without the depth; 0: no such test. (no_depth_write 2: also only before what is there, not at its depth) */
    uint8_t mask;                      /* what it writes: 0 colour and alpha, 1 colour, 2 alpha, 3 nothing */
    uint8_t flare, flare_k;            /* the sun's: 1 the whole square, 2 what is seen of it: both only counted; 3 the glow: fix times the second's points / the first's.
                                          flare_k: which of the frame's */
    uint8_t shadow;                    /* 1 a volume of shadow: writes nothing, the stencil counts its faces that the scenery hides, those that look at us less those that
                                          do not; 2 the sheet over the picture: where the count is not 0, the picture times 1 - the alpha it has there,
                                          with fix in the place of an alpha of 0 or of 1; in rooms (blend 1) times 1 - limit, the alpha stays */
    uint8_t full;                      /* its alpha counts as whole, whatever it is: where a shadow of people falls on it, it takes only the least (fix of the sheet) */
    uint8_t blank;                     /* a sheet that is seen through all over: it only writes its depth */
    uint8_t scissored;                 /* only inside scissor: the first and last column, the first and last line of a picture of 640 x 448 */
    uint8_t clamp;                     /* the texture does not repeat: 1 sideways, 2 up and down */
    int16_t scissor[4];                /* (columns under 0 or over 639: what a wide picture has at the sides) */
    float limit, fix;                  /* alpha under limit is cut; the fixed factor */
    const float (*clip)[4];            /* below */
    float cam[4][4];                   /* object to camera; clip: camera to clip of a 4:3 picture (rows, vectors on the left; y up, z 0 .. w) */
    int bones;                         /* skinned meshes: index of 3 x 4 floats a bone: columns x y z of its matrix */
    uint8_t shine;                     /* the second pass of streets (SpecularShader): light is a set of its own, see shine_of */
    uint32_t wounds[2];                /* the blood on clothes, a second pass of people: bones hit from behind, and from the front. The alpha is 1 at the vertices they lead
                                          on that side, 0 at the others */
    const ScarSea *sea;                /* the sea: the mesh is its columns and lines (p: column, line), tex the foam */
    const ScarRage *rage;              /* not a draw: what is in the picture so far goes through this. The depth and the stencil do not outlive it */
    uint32_t shader;                   /* the game's material and which function drew it: for scar_draw_shot */
    int kind;
    float tint[3];                     /* the material's colour: multiplies the vertices' */
    float fade[4];                     /* alpha near and far (1 = all), the distance it starts to change at, 1 / the length of the change (0: none) */
    float mix;                         /* mixed meshes: how much of the lit colour of day */
    int light;                         /* lit meshes: index of 8 x 4 floats: directions x y z of 4 lights, their colours, ambient */
} ScarItem;

extern int scar_draw_sharp;                                                /* --native-sharp N: how much later the smaller sizes of textures come in, eighths of a size (the PS2 has none for nearly all) */
extern int scar_draw_on, scar_draw_skip;

int scar_draw_option(const char *name, const char *value);
/* reads a piece and, when the rest can stay behind, leaves in it only the marks the game waits for: returns the bytes to send */
uint32_t scar_draw_send(uint8_t *chain, uint32_t bytes, int loose);
void scar_draw_state(const uint8_t *chain, uint32_t bytes);               /* a piece of the DMA chain a draw sent */
void scar_draw_copies(const uint8_t *const *programs, uint32_t n);        /* the matrices of the next kind 5 draws */
void scar_draw_mesh(int kind, uint32_t ctx, uint32_t shader, uint32_t buffer);    /* kinds of scar_p3d.c; after the game's own code */
int scar_draw_volume(uint32_t ctx, const float (*point)[4], const float away[3], const int16_t (*edge)[2], uint32_t edges, const int16_t (*face)[3], uint32_t faces);
void scar_draw_sea(uint32_t renderer);                                    /* pure3d::ps2OceanRenderer, just drawn */
void scar_draw_rage(uint32_t renderer);                                   /* where the game lays the blind rage over the picture */
/* 1: the scenery's draws (kinds 3 to 5) with this shader need not run the game's own code, which only builds their part of the chain:
   the state it would set is known from an earlier frame. Checked again one frame in 16, and when the shader changes */
int scar_draw_known(int kind, uint32_t ctx, uint32_t shader);
/* loose primitives (menus, letters, particles): their shader and matrices, then each piece of the chain with their vertices */
void scar_draw_begin(uint32_t ctx, uint32_t shader, uint32_t kind);
void scar_draw_loose(const uint8_t *piece, uint32_t bytes);
void scar_draw_frame(void);                                               /* at every finished frame */
void scar_draw_work(uint64_t *meshes, uint64_t *textures);     /* made since the start */
void scar_draw_report(void);
void scar_draw_level(int n, int of);                                      /* n of so many squares lit, shown for a moment */
void scar_draw_shot(void);             /* writes the next frame's list, its materials and the game's memory as DIR/shot-*, to look at on the PC */
void scar_draw_memory(const char *path);
#ifdef __vita__
#define SCAR_SHOT_DIR "ux0:data/scarfacewiy/logs/"
#else
#define SCAR_SHOT_DIR ""
#endif

#ifdef SCAR_BESIDE
/* --beside-halves: the second half of a picture has a hand of its own (scar_draw_b.c). Whoever calls these from another file reaches the one of its thread */
void scar_draw_half_b(int begun);      /* 0: a new picture; 1: the second half begins: what came before is the first's */
void scar_draw_lit_before(int from_before);  /* before 004f7fa0: the first hand says which lights it has, the second (_b) takes the last ones */
void scar_draw_lit_before_b(int from_before);
void scar_draw_complete(void);         /* the list of the picture that is over gets its last touches, before scar_draw_frame() or in it */
void scar_draw_left(int take);         /* what is known of the registers: 0 put down, 1 taken up */
void scar_draw_join(void);             /* the second hand's list behind the first's */
#ifndef SCAR_DRAW_FILE
uint32_t scar_draw_send_b(uint8_t *chain, uint32_t bytes, int loose);
void scar_draw_copies_b(const uint8_t *const *programs, uint32_t n);
void scar_draw_mesh_b(int kind, uint32_t ctx, uint32_t shader, uint32_t buffer);
int scar_draw_volume_b(uint32_t ctx, const float (*point)[4], const float away[3], const int16_t (*edge)[2], uint32_t edges, const int16_t (*face)[3], uint32_t faces);
void scar_draw_sea_b(uint32_t renderer);
void scar_draw_rage_b(uint32_t renderer);
int scar_draw_known_b(int kind, uint32_t ctx, uint32_t shader);
void scar_draw_begin_b(uint32_t ctx, uint32_t shader, uint32_t kind);
#define scar_draw_send(...) (hle_side() == 2 ? scar_draw_send_b : scar_draw_send)(__VA_ARGS__)
#define scar_draw_copies(...) (hle_side() == 2 ? scar_draw_copies_b : scar_draw_copies)(__VA_ARGS__)
#define scar_draw_mesh(...) (hle_side() == 2 ? scar_draw_mesh_b : scar_draw_mesh)(__VA_ARGS__)
#define scar_draw_volume(...) (hle_side() == 2 ? scar_draw_volume_b : scar_draw_volume)(__VA_ARGS__)
#define scar_draw_sea(...) (hle_side() == 2 ? scar_draw_sea_b : scar_draw_sea)(__VA_ARGS__)
#define scar_draw_rage(...) (hle_side() == 2 ? scar_draw_rage_b : scar_draw_rage)(__VA_ARGS__)
#define scar_draw_known(...) (hle_side() == 2 ? scar_draw_known_b : scar_draw_known)(__VA_ARGS__)
#define scar_draw_begin(...) (hle_side() == 2 ? scar_draw_begin_b : scar_draw_begin)(__VA_ARGS__)
#endif
#endif

/* ---- the back end */
/* what the Vita gives to textures and to meshes. The PC keeps to the same, so that running out of it shows there too */
#define SCAR_FRAME_BYTES (2u << 20)      /* what lives for one frame: volumes of shadow, letters, meshes that change */
#ifndef SCAR_VIDEO_BYTES
#define SCAR_VIDEO_BYTES (40u << 20)
#define SCAR_MAIN_BYTES (24u << 20)
#endif
void *scar_be_alloc(int video, size_t bytes);      /* 64-byte aligned; kept until scar_be_free or scar_be_reset; NULL: full */
void scar_be_free(int video, void *p, size_t bytes);      /* no list made from now on has it: used again some frames later. bytes: as asked for */
unsigned scar_be_room(int video);                  /* how much is free, in percent */
void scar_draw_smaller(ScarTexture *t);            /* fills the smaller sizes: far things read few points of the big one, far apart, and the GPU's cache misses each time */
void *scar_be_alloc_frame(size_t bytes);           /* for this frame only; NULL: full */
void scar_be_reset(void);                          /* waits for the GPU, frees all of scar_be_alloc */
void scar_be_texture(ScarTexture *t);              /* its pixels and palette are written */
/* the list and all it points to must stay as they are until the next scar_be_frame or scar_be_wait: another core may draw it (scar_be_thread) */
/* sky: the sky_n draws of the picture the sea mirrors, in the upper left 128 x 128 of 640 x 448; only looked at when the list has the sea */
void scar_be_frame(const ScarItem *item, uint32_t n, const ScarItem *sky, uint32_t sky_n, const float (*light)[8][4], const float (*bones)[SCAR_BONES * 3][4]);
extern const ScarItem *scar_be_behind;             /* set before scar_be_frame: the draws from number scar_be_front on are here (--beside-halves) */
extern uint32_t scar_be_front;
void scar_be_wait(void);                           /* until nothing is being drawn by the CPU */
void scar_be_blank(void);                          /* --beside: a blank of the screen came */
extern int scar_be_thread;                         /* --native-thread 0: drawn by the game's own thread */
extern int scar_be_parts;                          /* --gpu-parts 1: one frame in 256 is drawn five times more, to measure vertices, depth, shaders, and what the two below save */
extern int scar_be_cuts, scar_be_half;             /* --gpu-cuts 0: nothing left out; --gpu-half 1: colours reckoned in 16 bits (scar_draw_gxm.c) */
void scar_be_report(void);
void scar_be_faults(void);                         /* a line in the log: draws the GPU was not given, how far behind it was, the largest frame */
void scar_be_picture(const char *path);            /* writes the last picture the GPU made, as a .bmp */

#endif
