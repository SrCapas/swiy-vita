/* scar_draw_gxm.c without a Vita: sceGxm is what is below, two points of a picture with their stencil. A volume of shadow has a face in front of the first
   point (it is in the shadow), two in front of the second (one that looks at us, one that looks away: the shadow passes before it). Only the first may get dark.
   Built and run by test_gxm.sh. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/scar_draw_gxm.c"
#include "../../src/scar_pool.c"

uint8_t hle_ram[HLE_RAM_SIZE], hle_spr[0x4000];
uint64_t hle_frame;
int scar_draw_on = 1;
int scar_core4(void) { return 0; }
int scar_core4_or(int mask) { return mask; }
void scar_draw_smaller(ScarTexture *t) { (void)t; }
int scar_movie_tex(uintptr_t *t, float uv[4]) { (void)t; (void)uv; return 0; }

/* ---- the back end's surroundings */
SceGxmContext *hle_gxm_ctx;
SceGxmShaderPatcher *hle_gxm_patcher;
static const char *compiled[256];
static int programs;
int hle_gxm_init(void) { return 1; }
void hle_gxm_finish(void) {}
void hle_gxm_close_scene(void) {}
void hle_gxm_scene_owner(void (*f)(void)) { (void)f; }
int scar_beside;
SceUID sceKernelGetThreadId(void) { return 1; }
void *hle_gxm_mem_alloc_named(unsigned type, size_t n, SceUID *id, const char *name) { (void)type; (void)name; *id = 1; return calloc(1, n); }
SceGxmProgram *hle_gxm_compile(const char *src, int fragment, const char *what) { (void)fragment; (void)what; compiled[programs] = strdup(src); return (SceGxmProgram *)(uintptr_t)++programs; }
SceGxmShaderPatcherId hle_gxm_register(const SceGxmProgram *p) { return (SceGxmShaderPatcherId)p; }

/* ---- sceGxm: the state the stencil depends on, and which program with which blending */
typedef struct { SceGxmStencilFunc func; SceGxmStencilOp pass, hidden; int ref; } Side;
static Side front, behind;
static int two_sided, paints[2] = {1, 1};
typedef struct { const char *src; SceGxmBlendInfo b; int blends; } Paint;
static Paint paint[1024];
static int paints_n;
static const Paint *now;
static float par_now[4];
static uint8_t stencil_of[2];
static ScarVertex vert[8];
static int shades[2], trees[2], rest[2], failed, drawn;
static const void *volume_v, *sheet_v, *stream;

static struct { float par[4]; SceGxmBlendFactor left; } laid[8];     /* the draws of vert[4], for the alpha they leave */
static int laid_n = -1;
static int waters, strips[2];                                        /* vert[6], the sea, lies over the first point alone; vert[7], a strip of surf, over both */
static int unpainted_n, squares, blanks, depth_writes;
static int scenes, open_now, begin_fails = -1;
static const void *onto[2], *read_from;
static uint32_t told[256];
static int lags;
volatile unsigned int *sceGxmGetNotificationRegion() { return told; }

int scar_draw_sharp = 8;
#define FAIL(...) do { failed++; printf("WRONG: " __VA_ARGS__); } while (0)
static int side(const Side *s, uint8_t *v, int seen)                  /* seen: the depth test says yes */
{
    const SceGxmStencilOp op = seen ? s->pass : s->hidden;
    if (s->func == SCE_GXM_STENCIL_FUNC_NOT_EQUAL && *v == s->ref) return 0;
    if (s->func == SCE_GXM_STENCIL_FUNC_EQUAL && *v != s->ref) return 0;
    if (op == SCE_GXM_STENCIL_OP_INCR_WRAP) ++*v; else if (op == SCE_GXM_STENCIL_OP_DECR_WRAP) --*v;
    else if (op == SCE_GXM_STENCIL_OP_ZERO) *v = 0; else if (op == SCE_GXM_STENCIL_OP_REPLACE) *v = (uint8_t)s->ref;
    return 1;
}
static SceGxmDepthFunc depth_func;
static int edges_seen = -1, indoors, room_sheets[2];
int sceGxmDraw(SceGxmContext *c, SceGxmPrimitiveType p, SceGxmIndexFormat f, const void *i, unsigned n)
{
    (void)c; (void)p; (void)f; (void)i; (void)n;
    if (!open_now) FAIL("a draw outside of a scene\n");
    const Side *b = two_sided ? &behind : &front;
    if (!drawn++ && (par_now[1] > 0.99f || par_now[2] != 0 || par_now[3] != 0)) FAIL("the first sheet leaves an alpha of %g: a shadow would take that share of the sky, and of rooms\n", par_now[1] > 0.99f ? 1 : par_now[2]);
    if (stream == volume_v) {
        side(&front, &stencil_of[0], 1); side(b, &stencil_of[0], 0);  /* what stands in it: its far side is behind that */
        side(b, &stencil_of[1], 1);                                   /* we stand in it, and look at something beyond: nobody sees its near side */
        if (paints[0] || paints[1]) FAIL("a volume of shadow is painted\n");
        return 0;
    }
    unpainted_n += !paints[0] && !paints[1];
    if (stream == &vert[4] && laid_n >= 0 && laid_n < 8) { memcpy(laid[laid_n].par, par_now, 16); laid[laid_n++].left = now->blends ? now->b.alphaDst : SCE_GXM_BLEND_FACTOR_ZERO; }
    if (stream == &vert[3] && edges_seen >= 0) { const int second = edges_seen++ & 1; if (depth_writes == second || depth_func != (second ? SCE_GXM_DEPTH_FUNC_LESS : SCE_GXM_DEPTH_FUNC_LESS_EQUAL)) FAIL("soft edges, draw %d: depth %d, writes %d\n", edges_seen, (int)depth_func, depth_writes); }
    if (stream == &vert[6]) { waters += side(&front, &stencil_of[0], 1); return 0; }
    if (stream == &vert[7]) { for (int k = 0; k < 2; k++) strips[k] += side(&front, &stencil_of[k], 1); return 0; }
    /* only sheets that change nothing else than the depth or the stencil go without */
    const int only = stream == &vert[5] || (front.pass != SCE_GXM_STENCIL_OP_KEEP && stream == (const void *)sheet);
    if (only) { if (now->src && !(now->blends && now->b.colorDst == SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA)) FAIL("an unpainted sheet that would paint\n"); if (stream == &vert[5]) { blanks++; if (!depth_writes) FAIL("a wipe leaves the depth\n"); } }
    if (paints[0] != paints[1] || paints[0] == (unpainted || only)) FAIL("something is not painted, or a sheet that shows nothing is\n");
    if (indoors && stream == sheet_v) {
        if (!now->blends || now->b.colorDst != SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA) FAIL("a room's shadow asks the picture's alpha\n");
        for (int k = 0; k < 2; k++) room_sheets[k] += side(&front, &stencil_of[k], 1);
        return 0;
    }
    const int dark = now->blends && now->b.colorDst == SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    for (int k = 0; k < 2; k++) if (side(&front, &stencil_of[k], 1)) { shades[k] += dark; trees[k] += stream == &vert[3]; rest[k] += stream == &vert[4]; }
    return 0;
}
void sceGxmSetFrontStencilFunc(SceGxmContext *c, SceGxmStencilFunc f, SceGxmStencilOp a, SceGxmStencilOp b, SceGxmStencilOp p, unsigned char m, unsigned char w) { (void)c; (void)a; (void)m; (void)w; front.func = f; front.pass = p; front.hidden = b; }
void sceGxmSetBackStencilFunc(SceGxmContext *c, SceGxmStencilFunc f, SceGxmStencilOp a, SceGxmStencilOp b, SceGxmStencilOp p, unsigned char m, unsigned char w) { (void)c; (void)a; (void)m; (void)w; behind.func = f; behind.pass = p; behind.hidden = b; }
void sceGxmSetFrontStencilRef(SceGxmContext *c, unsigned r) { (void)c; front.ref = (int)r; }
void sceGxmSetTwoSidedEnable(SceGxmContext *c, SceGxmTwoSidedMode m) { (void)c; two_sided = m == SCE_GXM_TWO_SIDED_ENABLED; }
void sceGxmSetFrontFragmentProgramEnable(SceGxmContext *c, SceGxmFragmentProgramMode m) { (void)c; paints[0] = m == SCE_GXM_FRAGMENT_PROGRAM_ENABLED; }
void sceGxmSetBackFragmentProgramEnable(SceGxmContext *c, SceGxmFragmentProgramMode m) { (void)c; paints[1] = m == SCE_GXM_FRAGMENT_PROGRAM_ENABLED; }
int sceGxmSetVertexStream(SceGxmContext *c, unsigned k, const void *v) { (void)c; (void)k; stream = v; return 0; }
void sceGxmSetFragmentProgram(SceGxmContext *c, const SceGxmFragmentProgram *p) { (void)c; now = (const Paint *)p; if (!p) FAIL("no fragment program\n"); }
int sceGxmShaderPatcherCreateFragmentProgram(SceGxmShaderPatcher *q, const SceGxmShaderPatcherId id, SceGxmOutputRegisterFormat f, SceGxmMultisampleMode m, const SceGxmBlendInfo *b, const SceGxmProgram *v, SceGxmFragmentProgram **o)
{
    (void)q; (void)f; (void)m; (void)v;
    Paint *p = &paint[paints_n++];
    p->src = compiled[(uintptr_t)id - 1];
    if (b) { p->b = *b; p->blends = 1; }
    *o = (SceGxmFragmentProgram *)p;
    return 0;
}
int sceGxmShaderPatcherCreateVertexProgram(SceGxmShaderPatcher *q, SceGxmShaderPatcherId id, const SceGxmVertexAttribute *a, unsigned an, const SceGxmVertexStream *s, unsigned sn, SceGxmVertexProgram **o) { (void)q; (void)a; (void)an; (void)s; (void)sn; *o = (SceGxmVertexProgram *)id; return 0; }
/* a parameter: its name, + 1 << 20 for uPar */
const SceGxmProgramParameter *sceGxmProgramFindParameterByName(const SceGxmProgram *p, const char *name) { return strstr(compiled[(uintptr_t)p - 1], name) ? (const SceGxmProgramParameter *)(uintptr_t)(!strcmp(name, "uPar") ? 2 : 1) : NULL; }
unsigned sceGxmProgramParameterGetResourceIndex(const SceGxmProgramParameter *p) { (void)p; return 0; }
int sceGxmSetUniformDataF(void *u, const SceGxmProgramParameter *p, unsigned o, unsigned n, const float *v) { (void)u; (void)o; if ((uintptr_t)p == 2 && n == 4) memcpy(par_now, v, 16); return 0; }
static float room[4096];
int sceGxmReserveVertexDefaultUniformBuffer(SceGxmContext *c, void **u) { (void)c; *u = room; return 0; }
int sceGxmReserveFragmentDefaultUniformBuffer(SceGxmContext *c, void **u) { (void)c; *u = room; return 0; }
int sceGxmBeginScene(SceGxmContext *c, unsigned f, const SceGxmRenderTarget *t, const SceGxmValidRegion *r, SceGxmSyncObject *v, SceGxmSyncObject *s, const SceGxmColorSurface *o, const SceGxmDepthStencilSurface *d)
{ (void)c; (void)f; (void)t; (void)r; (void)v; (void)s; (void)d; if (open_now) FAIL("a scene in a scene\n"); if (scenes == begin_fails) { scenes++; return -1; } if (scenes < 2) onto[scenes] = o; scenes++; open_now = 1; stencil_of[0] = stencil_of[1] = 0; return 0; }
int sceGxmEndScene(SceGxmContext *c, const SceGxmNotification *v, const SceGxmNotification *f)
{ (void)c; (void)v; (void)f; if (!open_now) FAIL("no scene to end\n"); open_now = 0; if (f && !lags) *f->address = f->value; if (!paints[0] || !paints[1] || two_sided) FAIL("the scene leaves the state of the volumes behind\n"); return 0; }
#define NOTHING(name, ...) void name(__VA_ARGS__) {}
#define ZERO(type, name, ...) type name(__VA_ARGS__) { return 0; }
#pragma GCC diagnostic ignored "-Wunused-parameter"
static int finishes;
void sceGxmFinish(SceGxmContext *c) { (void)c; finishes++; }
NOTHING(sceGxmSetBackDepthFunc, SceGxmContext *c, SceGxmDepthFunc f)
void sceGxmSetFrontDepthFunc(SceGxmContext *c, SceGxmDepthFunc f) { (void)c; depth_func = f; }
NOTHING(sceGxmSetBackDepthWriteEnable, SceGxmContext *c, SceGxmDepthWriteMode f)
void sceGxmSetFrontDepthWriteEnable(SceGxmContext *c, SceGxmDepthWriteMode f) { (void)c; depth_writes = f == SCE_GXM_DEPTH_WRITE_ENABLED; }
NOTHING(sceGxmSetCullMode, SceGxmContext *c, SceGxmCullMode f)
NOTHING(sceGxmSetDefaultRegionClipAndViewport, SceGxmContext *c, unsigned x, unsigned y)
static int one_tile;
void sceGxmSetRegionClip(SceGxmContext *c, SceGxmRegionClipMode m, unsigned a, unsigned b, unsigned d, unsigned e) { (void)c; one_tile++; if (a | b || d != 31 || e != 31) FAIL("another clip than one tile\n"); }
NOTHING(sceGxmSetViewport, SceGxmContext *c, float a, float b, float d, float e, float f, float g)
NOTHING(sceGxmSetVertexProgram, SceGxmContext *c, const SceGxmVertexProgram *p)
void sceGxmSetFrontVisibilityTestEnable(SceGxmContext *c, SceGxmVisibilityTestMode m) { (void)c; squares += m == SCE_GXM_VISIBILITY_TEST_ENABLED; }
NOTHING(sceGxmSetFrontVisibilityTestIndex, SceGxmContext *c, unsigned m)
NOTHING(sceGxmSetFrontVisibilityTestOp, SceGxmContext *c, SceGxmVisibilityTestOp m)
int sceGxmSetFragmentTexture(SceGxmContext *c, unsigned k, const SceGxmTexture *t) { memcpy(&read_from, t, sizeof read_from); return 0; }
ZERO(int, sceGxmSetVisibilityBuffer, SceGxmContext *c, void *b, unsigned n)
ZERO(int, sceGxmCreateRenderTarget, const SceGxmRenderTargetParams *p, SceGxmRenderTarget **t)
ZERO(int, sceGxmColorSurfaceInit, SceGxmColorSurface *s, SceGxmColorFormat f, SceGxmColorSurfaceType t, SceGxmColorSurfaceScaleMode m, SceGxmOutputRegisterSize r, unsigned w, unsigned h, unsigned n, void *d)
ZERO(int, sceGxmDepthStencilSurfaceInit, SceGxmDepthStencilSurface *s, SceGxmDepthStencilFormat f, SceGxmDepthStencilSurfaceType t, unsigned n, void *d, void *e)
int sceGxmTextureInitLinear(SceGxmTexture *t, const void *d, SceGxmTextureFormat f, unsigned w, unsigned h, unsigned m) { memcpy(t, &d, sizeof d); return 0; }
ZERO(int, sceGxmTextureSetLodBias, SceGxmTexture *t, unsigned b)
ZERO(int, sceGxmTextureSetMagFilter, SceGxmTexture *t, SceGxmTextureFilter f)
ZERO(int, sceGxmTextureSetMinFilter, SceGxmTexture *t, SceGxmTextureFilter f)
ZERO(int, sceGxmTextureSetMipFilter, SceGxmTexture *t, SceGxmTextureMipFilter f)
ZERO(int, sceGxmTextureSetPalette, SceGxmTexture *t, const void *p)
ZERO(int, sceGxmTextureSetUAddrMode, SceGxmTexture *t, SceGxmTextureAddrMode f)
ZERO(int, sceGxmTextureSetVAddrMode, SceGxmTexture *t, SceGxmTextureAddrMode f)
ZERO(int, sceKernelChangeThreadPriority, SceUID t, int p)
ZERO(int, sceKernelDelayThread, SceUInt us)
ZERO(SceUID, sceKernelCreateSema, const char *n, SceUInt a, int b, int c, SceKernelSemaOptParam *o)
ZERO(SceUID, sceKernelCreateThread, const char *n, SceKernelThreadEntry e, int p, SceSize s, SceUInt a, int c, const SceKernelThreadOptParam *o)
ZERO(SceUInt64, sceKernelGetProcessTimeWide, void)
ZERO(int, sceKernelPollSema, SceUID s, int n)
ZERO(int, sceKernelSignalSema, SceUID s, int n)
ZERO(int, sceKernelStartThread, SceUID t, SceSize n, void *a)
ZERO(int, sceKernelWaitSema, SceUID s, int n, SceUInt *t)

/* ---- the list: as scar_draw.c makes it */
static ScarItem item[32];
static uint16_t ind[6];
static ScarMesh mesh[8];
static ScarItem *add(uint32_t *n, int m)
{
    static float clip[4][4] = {{1}, {0, 1}, {0, 0, 1}, {0, 0, 0, 1}};
    ScarItem *t = &item[(*n)++];
    memset(t, 0, sizeof *t);
    t->mesh = &mesh[m];
    t->clip = (const float(*)[4])clip;
    t->scissor[1] = 639; t->scissor[3] = 447;
    return t;
}
int main(void)
{
    scar_be_half = 1;                                                  /* both sets are made */
    for (int k = 0; k < 8; k++) { mesh[k].v = &vert[k]; mesh[k].i = ind; mesh[k].in = 6; mesh[k].vn = 4; mesh[k].scale = 1; }
    volume_v = &vert[1]; sheet_v = &vert[2];
    scar_be_thread = 0;
    for (int way = 0; way < 8; way++) {                               /* 1: the volumes have the whole scissor, 2: a map with its own before and after */
        uint32_t n = 0;
        add(&n, 0);
        if (way & 2) { ScarItem *t = add(&n, 0); t->scissored = 1; t->scissor[0] = 100; t->scissor[1] = 200; }
        add(&n, 0)->blend = 1;
        { ScarItem *t = add(&n, 5); t->blend = 1; t->mask = 1; t->on_top = 1; t->blank = 1; }      /* wipe(): the depth is as new */
        add(&n, 0);
        for (int k = 0; k < 3; k++) { ScarItem *t = add(&n, 1); t->shadow = 1; t->mask = 3; t->no_depth_write = 1; if (!(way & 1)) memset(t->scissor, 0, sizeof t->scissor); }
        { ScarItem *t = add(&n, 2); t->shadow = 2; t->mask = 1; t->on_top = 1; if (!(way & 1)) memset(t->scissor, 0, sizeof t->scissor); }
        if (way & 4) {                                                /* once more: the first count is not to be in the second */
            add(&n, 0);
            for (int k = 0; k < 2; k++) { ScarItem *t = add(&n, 1); t->shadow = 1; t->mask = 3; }
            ScarItem *t = add(&n, 2); t->shadow = 2; t->mask = 1; t->on_top = 1;
        }
        { ScarItem *t = add(&n, 3); t->mask = 2; t->on_top = 1; }     /* the shine's sheet, a tree's shadow */
        add(&n, 3)->blend = 6;
        add(&n, 4);
        if (way & 2) { ScarItem *t = add(&n, 0); t->scissored = 1; t->scissor[0] = 100; t->scissor[1] = 200; }
        shades[0] = shades[1] = drawn = 0;
        memset(trees, 0, sizeof trees); memset(rest, 0, sizeof rest);
        scar_be_frame(item, n, NULL, 0, NULL, NULL);
        if (trees[0] || trees[1] != 2) FAIL("list %d: shine and trees over the shadow %d, beside it %d\n", way, trees[0], trees[1]);
        if (rest[0] != 1 || rest[1] != 1) FAIL("list %d: what comes after is drawn %d and %d times\n", way, rest[0], rest[1]);
        if (shades[0] != (way & 4 ? 2 : 1)) FAIL("list %d: the point in the shadow got dark %d times\n", way, shades[0]);
        if (shades[1] != 0) FAIL("list %d: the point behind the shadow got dark %d times\n", way, shades[1]);
        if (drawn < (int)n) FAIL("list %d: %d draws of %u\n", way, drawn, (unsigned)n);
        if (par_now[2] != 1 || par_now[3] != 0) FAIL("list %d: after the shadows the alpha is still changed\n", way);
    }
    /* the alpha that is left for the shadows: the hour's number (the sheet's) of what is whole, and of all that the PS2 marks so (leaves, sunshades), blended or not */
    {
        uint32_t n = 0;
        add(&n, 0);
        for (int k = 0; k < 4; k++) { ScarItem *t = add(&n, 4); t->full = k & 1; t->blend = k >> 1; }
        { ScarItem *t = add(&n, 1); t->shadow = 1; t->mask = 3; }
        { ScarItem *t = add(&n, 2); t->shadow = 2; t->mask = 1; t->on_top = 1; t->fix = 0.25f; }
        add(&n, 4)->full = 1;
        laid_n = drawn = 0;
        scar_be_frame(item, n, NULL, 0, NULL, NULL);
        if (laid_n != 5) FAIL("the alpha for shadows: %d draws of 5\n", laid_n);
        for (int k = 0; k < 2; k++) if (laid[k].par[1] != (k ? -1 : 0.998f) || laid[k].par[2] != 0.25f || laid[k].par[3] != 0.25f) FAIL("alpha for shadows %d: from %g on it is %g, for none %g\n", k, laid[k].par[1], laid[k].par[2], laid[k].par[3]);
        if (laid[2].left != SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA || laid[3].left != SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_ALPHA) FAIL("alpha for shadows under what blends: %d and %d\n", (int)laid[2].left, (int)laid[3].left);
        if (laid[4].par[1] != -1 || laid[4].par[2] != 1) FAIL("after the shadows what is whole leaves %g\n", laid[4].par[2]);
        laid_n = -1;
    }
    /* in a room: the sheet takes its own share, once, only where the shadow is; the alpha before it stays as it was, and the trees after it are drawn on it too */
    {
        uint32_t n = 0;
        add(&n, 0);
        add(&n, 4);
        for (int k = 0; k < 3; k++) { ScarItem *t = add(&n, 1); t->shadow = 1; t->mask = 3; t->no_depth_write = 1; }
        { ScarItem *t = add(&n, 2); t->shadow = 2; t->mask = 1; t->on_top = 1; t->blend = 1; t->limit = 0.5f; }
        add(&n, 3)->blend = 6;
        indoors = 1; room_sheets[0] = room_sheets[1] = laid_n = drawn = 0;
        memset(trees, 0, sizeof trees);
        scar_be_frame(item, n, NULL, 0, NULL, NULL);
        if (room_sheets[0] != 1 || room_sheets[1] != 0) FAIL("a room: the shadow is painted %d times, beside it %d\n", room_sheets[0], room_sheets[1]);
        if (laid_n != 1 || laid[0].par[2] != 1 || laid[0].par[3] != 0) FAIL("a room: the alpha before the shadow is changed\n");
        if (trees[0] != 1 || trees[1] != 1) FAIL("a room: what comes after is drawn %d and %d times\n", trees[0], trees[1]);
        indoors = 0; laid_n = -1;
    }
    /* the blind rage after shadows, a map with its scissor after it: read from the picture of the first scene, painted into another that is not shown, all goes on */
    static ScarRage rage_now;
    for (int way = 0; way < 12; way++) {
        uint32_t n = 0;
        const int was = shown;
        add(&n, 0);
        { ScarItem *t = add(&n, 1); t->shadow = 1; t->mask = 3; }
        { ScarItem *t = add(&n, 2); t->shadow = 2; t->mask = 1; t->on_top = 1; }
        const int with = way % 4 != 3, broken = way == 6;
        if (with) add(&n, 2)->rage = &rage_now;
        add(&n, 3)->blend = 6;
        { ScarItem *t = add(&n, 4); t->scissored = 1; t->scissor[0] = 100; t->scissor[1] = 200; }
        scenes = 0;
        begin_fails = broken ? 1 : -1;
        memset(trees, 0, sizeof trees); memset(rest, 0, sizeof rest);
        scar_be_frame(item, n, NULL, 0, NULL, NULL);
        begin_fails = -1;
        if (open_now) FAIL("rage %d: a scene is left open\n", way);
        if (scenes != 1 + with) FAIL("rage %d: %d scenes\n", way, scenes);
        if (shown == was || shown == cur || cur == spare || spare == shown) FAIL("rage %d: shown %d after %d, next %d, spare %d\n", way, shown, was, cur, spare);
        if (onto[0] == &surf[was < 0 ? 9 : was] || (with && !broken && (onto[1] == onto[0] || onto[1] == &surf[was < 0 ? 9 : was]))) FAIL("rage %d: painted over what is shown, or read\n", way);
        if (&surf[shown] != onto[with && !broken]) FAIL("rage %d: another picture is shown\n", way);
        if (!broken && (rest[0] != 1 || rest[1] != 1)) FAIL("rage %d: what comes after is drawn %d and %d times\n", way, rest[0], rest[1]);
        if (!broken && (trees[0] != with || trees[1] != 1)) FAIL("rage %d: trees %d and %d\n", way, trees[0], trees[1]);
    }
    if (blanks != 8) FAIL("%d wipes of 8\n", blanks);
    /* the surf on a beach: strips before the sea are drawn with it, on the sea alone, and no mark of that is left for the shadows; without a sea, after it, or beyond an edge they are not */
    {
        static ScarSea water;
        static ScarTexture foam;
        for (int way = 0; way < 4; way++) {                           /* 0: as it should be, 1: no sea, 2: the strips after it, 3: far aside */
            uint32_t n = 0;
            add(&n, 0);
            for (int k = 0; k < 2; k++) {
                if (k == (way != 2) && way != 1) { ScarItem *t = add(&n, 6); t->sea = &water; t->tex = &foam; }
                else if (k != (way != 2)) for (int j = 0; j < 2; j++) { ScarItem *t = add(&n, 7); t->mask = 2; t->blend = 1; t->on_top = 1; if (way == 3) { t->cam[0][0] = t->cam[1][1] = t->cam[2][2] = t->cam[3][3] = 1; } }
            }
            if (way == 3) { for (int j = 0; j < 3; j++) { mesh[7].bounds[j] = 8; mesh[7].bounds[3 + j] = 9; } }
            { ScarItem *t = add(&n, 1); t->shadow = 1; t->mask = 3; }
            { ScarItem *t = add(&n, 2); t->shadow = 2; t->mask = 1; t->on_top = 1; t->fix = 0.25f; }
            waters = strips[0] = strips[1] = shades[0] = shades[1] = 0;
            scar_be_frame(item, n, NULL, 0, NULL, NULL);
            /* the cover, the marks, the foam, what shadows take */
            if (waters != (way == 1 ? 0 : way ? 2 : 4)) FAIL("surf %d: the sea is drawn %d times\n", way, waters);
            if (strips[0] != (way ? 0 : 2) || strips[1]) FAIL("surf %d: %d strips on the sea, %d on the land\n", way, strips[0], strips[1]);
            if (shades[0] != 1 || shades[1]) FAIL("surf %d: after it the shadow is %d and %d\n", way, shades[0], shades[1]);
        }
        memset(mesh[7].bounds, 0, sizeof mesh[7].bounds);
    }
    /* near leaves in two draws: what is solid with its depth, then the soft edges only before what is there, and the next as ever */
    {
        uint32_t n = 0;
        for (int k = 0; k < 4; k++) { ScarItem *t = add(&n, 3); t->blend = 1; t->mask = 1; t->cut = !(k & 1); t->no_depth_write = k & 1 ? 2 : 0; }
        edges_seen = 0;
        scar_be_frame(item, n, NULL, 0, NULL, NULL);
        if (edges_seen != 4) FAIL("soft edges: %d draws of 4\n", edges_seen);
        edges_seen = -1;
    }
    /* what is beyond an edge is not sent, what crosses it is; without a box, or with bones, all is */
    {
        static const struct { float at[3], half; int bones, flare, gone; } way[] = {{{0, 0, 0}, 0.5f}, {{1.2f, 0, 0}, 0.5f}, {{-1.2f, 0, 0}, 0.5f}, {{1.5f, 0, 0}, 0.1f, 0, 0, 1}, {{-1.5f, 0, 0}, 0.1f, 0, 0, 1},
            {{1.2f, 0, 0}, 0.1f}, {{0, 1.2f, 0}, 0.1f, 0, 0, 1}, {{0, -1.2f, 0}, 0.1f, 0, 0, 1}, {{0, 1.05f, 0}, 0.1f}, {{0, 0, 0}, 5}, {{9, 9, 0}, 0}, {{9, 0, 0}, 1, 1}, {{9, 0, 0}, 1, 0, 1}, {{0, 0, -3}, 1, 0, 0, 1}, {{0, 0, -1.5f}, 1}};
        static float clip[4][4] = {{1}, {0, 1}, {0, 0, 1, 1}, {0, 0, 0, 1}}, wide[4][4] = {{1}, {0, 1}, {0, 0, 1}, {0, 0, 0, 1}};      /* w = 1 + z; w = 1 */
        for (int k = 0; k < (int)(sizeof way / sizeof *way); k++) for (int from = 0; from < 2; from++) {
            uint32_t n = 0;
            ScarItem *t = add(&n, 4);
            t->clip = (const float(*)[4])(way[k].at[2] ? clip : wide);
            for (int j = 0; j < 4; j++) t->cam[j][j] = 1;
            for (int j = 0; j < 3; j++) { mesh[4].bounds[j] = way[k].at[j] - way[k].half; mesh[4].bounds[3 + j] = way[k].at[j] + way[k].half; mesh[4].origin[j] = from ? way[k].at[j] : 0; }
            mesh[4].skinned = way[k].bones; mesh[4].sv = (void *)&vert[4]; t->flare = way[k].flare;
            rest[0] = 0;
            scar_be_frame(item, n, NULL, 0, NULL, &(const float[SCAR_BONES * 3][4]){{0}});
            if (rest[0] != !way[k].gone) FAIL("edge %d, origin %d: drawn %d times\n", k, from, rest[0]);
        }
        memset(mesh[4].bounds, 0, sizeof mesh[4].bounds); memset(mesh[4].origin, 0, sizeof mesh[4].origin);
        mesh[4].skinned = 0;
    }
    /* --gpu-parts: five scenes more in one frame of 256, into the picture that is not shown; nothing of them is counted */
    {
        uint32_t n = 0;
        add(&n, 0);
        add(&n, 0)->flare = 1;
        { ScarItem *t = add(&n, 1); t->shadow = 1; t->mask = 3; }
        { ScarItem *t = add(&n, 2); t->shadow = 2; t->mask = 1; t->on_top = 1; }
        add(&n, 4);
        for (int on = 0; on < 2; on++) {
            scar_be_parts = on;
            while (n_frames % 256 != 255) scar_be_frame(item, n, NULL, 0, NULL, NULL);
            const uint64_t calls = n_calls;
            const int was = shown;
            scenes = squares = one_tile = unpainted_n = 0;
            memset(rest, 0, sizeof rest);
            scar_be_frame(item, n, NULL, 0, NULL, NULL);
            if (scenes != 1 + 5 * on || one_tile != on || squares != 1) FAIL("parts %d: %d scenes, %d of one tile, %d squares counted\n", on, scenes, one_tile, squares);
            if (n_calls != calls + n || verts_now != 4 * n || shown == was || shown == cur || unpainted) FAIL("parts %d: the frame's numbers are not its own\n", on);
            if (rest[0] != 1 + 5 * on || unpainted_n != 5 * on) FAIL("parts %d: drawn %d times, %d not painted\n", on, rest[0], unpainted_n);
        }
        scar_be_parts = 0;
    }
    /* a GPU that falls behind: nobody writes into the memory it still reads */
    { uint32_t n = 0; add(&n, 0); finishes = 0; lags = 1; for (int k = 0; k < FRAMES - 1; k++) scar_be_frame(item, n, NULL, 0, NULL, NULL); if (finishes) FAIL("waited for the GPU too soon\n"); scar_be_frame(item, n, NULL, 0, NULL, NULL); if (!finishes) FAIL("the GPU is %d frames behind, and was not waited for\n", FRAMES); lags = 0; }
    /* the 16-bit set: only the texture's place and the numbers of the draw stay in 32 */
    {
        int found = 0;
        for (int k = 0; k < programs; k++) {
            if (!compiled[k] || !strstr(compiled[k], "hPar = half4(uPar)")) continue;
            found++;
            const char *q = compiled[k];
            for (int f = 0; (q = strstr(q, "float")); q += 5, f++) if (strncmp(q, f ? "float4 uPar" : "float2 oUv", 10)) FAIL("a 16-bit program with %.12s\n", q);
            if (!strstr(compiled[k], "return") || strstr(strstr(compiled[k], "{"), "uPar.")) FAIL("a 16-bit program is not whole:\n%s\n", compiled[k]);
        }
        if (found != 2 * BLENDS || !halved) FAIL("%d 16-bit programs\n", found);
        if (getenv("SHOW")) for (int k = 0; k < programs; k++) if (compiled[k] && strstr(compiled[k], "hPar =")) puts(compiled[k]);
    }
    if (refused[0] | refused[1] | refused[2]) FAIL("a draw was refused\n");
    printf(failed ? "gxm: %d WRONG\n" : "gxm: all right\n", failed);
    return failed != 0;
}
