/* scar_draw_gxm.c - scar_draw's back end on the Vita: sceGxm, on PS2RC's context (hle_vita_gxm.h, by Handsome-B).
 *
 * A finished frame's list is drawn into one of two pictures of 960 x 544; PS2RC's present puts the last one on the screen
 * (hle_pack_display_tex). 16:9 with the height of the game's 4:3 picture: run with --aspect 16:9. The shaders and the way of
 * drawing are those of vita/room/room.c. One frame in 64 is timed alone, waiting for the GPU. */
#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "scar_movie.h"
#include "hle.h"
#include "hle_vita_gxm.h"
#include "scar_show.h"
#include "scar_draw.h"
#include "scar_beside.h"
#include "scar_cores.h"
#include "scar_pool.h"

#define W 960
#define H 544
#define CDRAM SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW
#define MAIN SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_NC_RW
#define VIDEO_BYTES SCAR_VIDEO_BYTES
#define MAIN_BYTES SCAR_MAIN_BYTES
#define FRAME_BYTES SCAR_FRAME_BYTES
#define PICTURES 3                     /* one is shown, one is made; the third is only for the blind rage, which reads one and makes another */
#define FRAMES 4                       /* one being made, one being drawn by the other core, and the GPU may still read the last two */

static int state;                      /* 0 not started, 1 up, -1 failed */
static uint8_t *video_mem, *main_mem, *frame_mem;
static size_t frame_at, frame_top;
static ScarPool pool[2];                 /* main_mem, video_mem */
static uint32_t pool_frame;              /* frames sent to be drawn */
static unsigned frame_k;
static SceGxmRenderTarget *target;
static SceGxmColorSurface surf[PICTURES];
static SceGxmTexture picture[PICTURES], white;
static uint32_t *picture_mem[PICTURES];
static SceGxmDepthStencilSurface depth;
static int cur, last = 1, spare = 2, shown = -1;     /* made now, made before; never two the same. shown: last, once there is one */
/* the sun's squares: the GPU counts the points of each that pass the depth test, a row of numbers for each of its four cores; read when it is surely done */
#define CORES 4
#define SEEN_STEP 0x100
static uint8_t *seen_mem;              /* FRAMES x CORES x SEEN_STEP */
static const ScarTexture *seen_tex[FRAMES][SCAR_FLARES];
static struct { const ScarTexture *tex; float part; } seen[SCAR_FLARES];
static uint64_t n_seen, n_squares;
static uint64_t n_frames, n_calls, n_tris, us_cpu, us_gpu, n_timed, n_failed;
/* what the GPU was not given, by who refused it: the vertices' uniforms, the points', the draw; and the first answer of each */
static uint32_t refused[3];
static int refused_as[3];
static uint64_t n_outside, verts_outside;       /* whole meshes beyond the edges of the picture: not sent */
static uint32_t verts_now, verts_most, draws_most, behind_most, n_held;
static volatile uint32_t *done_at;     /* the GPU writes here the number of the last frame it has painted */
static int refuse(int who, int e) { if (!refused[who]++) refused_as[who] = e; return 0; }

/* ------------------------------------------------------------------ shaders */
#define FRAGMENT_OUT "float4 out oPos : POSITION, float2 out oUv : TEXCOORD0, float4 out oCol : COLOR)\n{\n"
#define PLACE "    float3 p = aPos * uScale.x;\n    float4 at = uX * p.x + uY * p.y + uZ * p.z + uT;\n    oPos = at;\n    oUv = aUv * uScale.y;\n"
#define FADE "    col.xyz = col.xyz * uTint.xyz;\n    col.w = col.w * (uFade.x + (uFade.y - uFade.x) * saturate((at.w - uFade.z) * uFade.w));\n    oCol = col;\n"      /* by the distance */
/* what does not blend leaves in the picture's alpha how much of its light is light 0's, for the shadows of people to take away (uTint.w 0). uL0.w: 0 for people in rooms, else 1 */
#define FIRST_LIGHT "    if (uTint.w < 0.5) oCol.w = clamp(dot(uL0.xyz, float3(0.299, 0.587, 0.114)) * e.x * uL0.w / 255.0, 1.0 / 255.0, 1.0);\n"
static const char vs_plain[] =
    "void main(float3 aPos, float2 aUv, float4 aCol,\n"
    "          uniform float4 uX, uniform float4 uY, uniform float4 uZ, uniform float4 uT, uniform float4 uScale, uniform float4 uFade, uniform float4 uTint,\n" FRAGMENT_OUT PLACE
    "    float4 col = aCol;\n" FADE "}\n";
/* the normal comes in the colour's place; colours 0 .. 255, 128 = 1, as the fragment shader takes them (/ 255) */
static const char vs_lit[] =
    "void main(float3 aPos, float2 aUv, float4 aCol,\n"
    "          uniform float4 uX, uniform float4 uY, uniform float4 uZ, uniform float4 uT, uniform float4 uScale, uniform float4 uFade, uniform float4 uTint,\n"
    "          uniform float4 uNx, uniform float4 uNy, uniform float4 uNz,\n"
    "          uniform float4 uL0, uniform float4 uL1, uniform float4 uL2, uniform float4 uL3, uniform float4 uAmb,\n" FRAGMENT_OUT PLACE
    "    float3 n = aCol.xyz * uScale.z;\n"
    "    float4 e = max(uNx * n.x + uNy * n.y + uNz * n.z, float4(0.0, 0.0, 0.0, 0.0));\n"
    "    float3 c = uAmb.xyz + uL0.xyz * e.x + uL1.xyz * e.y + uL2.xyz * e.z + uL3.xyz * e.w;\n"
    "    float4 col = float4(saturate(c / 255.0), 128.0 / 255.0);\n" FADE FIRST_LIGHT "}\n";
/* the sea (ScarSea, scar_draw.h; sea_point in scar_draw.c is the same in C). aPos: column, line. Places are from the eye, so that near waves stay exact.
   uWave: the game's rows 30 .. 61, their speeds replaced by how far each wave is now, in turns, and their numbers in turns too; uGrid: x of a column (step, first),
   how y goes by the column (step, first); uGrid2: first line, a line, y of line 0, how far the sight goes; uRight, uUp, uAhead: the camera, uFrom where it is (w: near);
   uLevel: the sea's height, mirror's strength by the angle (times, plus), alpha; uFar: where the mirror covers all (from, 1 / range), foam's size;
   uShine: strength, power; uFoam: from, times, u, v */
static const char vs_sea[] =
    "float3 ray(float2 g, float4 grid, float4 grid2, float3 right, float3 up, float3 ahead)\n{\n"
    "    float y = (grid2.x + g.y * grid2.y) * (g.x * grid.z + grid.w) + grid2.z;\n"
    "    return right * (g.x * grid.x + grid.y) + up * y + ahead;\n}\n"
    "float3 level(float3 d, float3 from, float first, float reach, float height)\n{\n"
    "    float down = max(abs(d.y), 0.0000001);\n"
    "    return from + d * (first + min(abs(from.y + d.y * first - height) / down, reach));\n}\n"
    "void main(float3 aPos, uniform float4 uX, uniform float4 uY, uniform float4 uZ, uniform float4 uT, uniform float4 uWave[32],\n"
    "          uniform float4 uGrid, uniform float4 uGrid2, uniform float4 uRight, uniform float4 uUp, uniform float4 uAhead, uniform float4 uFrom,\n"
    "          uniform float4 uLevel, uniform float4 uFar, uniform float4 uColour, uniform float4 uShine, uniform float4 uSun, uniform float4 uFoam,\n"
    "          float4 out oPos : POSITION, float2 out oUv : TEXCOORD0, float3 out oLook : TEXCOORD1, float4 out oCol : COLOR)\n{\n"
    "    float3 d = ray(aPos.xy, uGrid, uGrid2, uRight.xyz, uUp.xyz, uAhead.xyz);\n"
    "    float3 p = level(d, uFrom.xyz, uFrom.w, uGrid2.w, uLevel.x);\n"
    "    float3 q = level(ray(aPos.xy - float2(0.0, 1.0), uGrid, uGrid2, uRight.xyz, uUp.xyz, uAhead.xyz), uFrom.xyz, uFrom.w, uGrid2.w, uLevel.x);\n"
    "    float dense = aPos.y < 0.5 ? 0.0 : 0.5 / max(length(p.xz - q.xz), 0.0001);\n"
    "    float3 move = float3(0.0, 0.0, 0.0);\n"
    "    float3 n = float3(0.0, 1.0, 0.0);\n"
    "    for (int k = 0; k < 4; k++) {\n"
    "        float4 a = saturate(uWave[k * 8 + 6] * dense - 1.0) * uWave[k * 8];\n"
    "        float4 turn = frac(uWave[k * 8 + 5] - uWave[k * 8 + 1] * p.x - uWave[k * 8 + 2] * p.z) * 6.2831853;\n"
    "        float4 s = a * sin(turn);\n"
    "        float4 c = a * cos(turn);\n"
    "        move += float3(dot(s, uWave[k * 8 + 3]), dot(c, float4(1.0, 1.0, 1.0, 1.0)), dot(s, uWave[k * 8 + 4]));\n"
    "        n -= float3(dot(s, uWave[k * 8 + 1]) * 6.2831853, dot(c, uWave[k * 8 + 7]), dot(s, uWave[k * 8 + 2]) * 6.2831853);\n"
    "    }\n"
    "    n = normalize(n);\n"
    "    float3 at = p + move;\n"
    "    oPos = uX * at.x + uY * at.y + uZ * at.z + uT;\n"
    "    float away = max(length(at), 0.0001);\n"
    "    float3 v = normalize(d) * -1.0;\n"
    "    float nv = dot(n, v);\n"
    "    float3 shine = n * (2.0 * dot(n, uSun.xyz)) - uSun.xyz;\n"
    "    float s0 = min(pow(max(dot(shine, at) / -away, 0.0001), uShine.y), 1.0) * uShine.x;\n"
    "    float cover = uLevel.w * ((1.0 - min(abs(nv), 1.0)) * uLevel.y + uLevel.z) + saturate((away - uFar.x) * uFar.y);\n"
    "    oCol = saturate(float4(uColour.xyz + float3(s0, s0, s0), cover));\n"
    "    float2 mirror = float2(v.x - 2.0 * nv * n.x, v.z - 2.0 * nv * n.z) * 0.494 + float2(0.5, 0.5);\n"
    "    oUv = float2(p.x, p.z) * uFar.z + uFoam.zw;\n"
    "    oLook = float3(mirror.x, mirror.y, saturate((at.y - uFoam.x) * uFoam.y));\n}\n";
/* four bones a vertex, three rows a bone; then as above. %s: what more it is given, the alpha, and more to do */
static const char vs_skin[] =
    "void main(float3 aPos, float2 aUv, float4 aNrm, float4 aBone, float4 aWgt,\n"
    "          uniform float4 uX, uniform float4 uY, uniform float4 uZ, uniform float4 uT, uniform float4 uScale,\n"
    "          uniform float4 uNx, uniform float4 uNy, uniform float4 uNz,\n"
    "          uniform float4 uL0, uniform float4 uL1, uniform float4 uL2, uniform float4 uL3, uniform float4 uAmb,\n"
    "          uniform float4 uBone[96],%s\n" FRAGMENT_OUT
    "    float4 q = float4(aPos * uScale.x, 1.0);\n"
    "    float3 m = aNrm.xyz * uScale.z;\n"
    "    int b0 = int(aBone.x) * 3, b1 = int(aBone.y) * 3, b2 = int(aBone.z) * 3, b3 = int(aBone.w) * 3;\n"
    "    float4 r0 = uBone[b0] * aWgt.x + uBone[b1] * aWgt.y + uBone[b2] * aWgt.z + uBone[b3] * aWgt.w;\n"
    "    float4 r1 = uBone[b0 + 1] * aWgt.x + uBone[b1 + 1] * aWgt.y + uBone[b2 + 1] * aWgt.z + uBone[b3 + 1] * aWgt.w;\n"
    "    float4 r2 = uBone[b0 + 2] * aWgt.x + uBone[b1 + 2] * aWgt.y + uBone[b2 + 2] * aWgt.z + uBone[b3 + 2] * aWgt.w;\n"
    "    float3 p = float3(dot(r0, q), dot(r1, q), dot(r2, q));\n"
    "    float3 n = float3(dot(r0.xyz, m), dot(r1.xyz, m), dot(r2.xyz, m));\n"
    "    oPos = uX * p.x + uY * p.y + uZ * p.z + uT;\n"
    "    oUv = aUv * uScale.y;\n"
    "    float4 e = max(uNx * n.x + uNy * n.y + uNz * n.z, float4(0.0, 0.0, 0.0, 0.0));\n"
    "    float3 c = uAmb.xyz + uL0.xyz * e.x + uL1.xyz * e.y + uL2.xyz * e.z + uL3.xyz * e.w;\n"
    "    oCol = float4(saturate(c / 255.0), %s);\n%s}\n";
/* the walls and floors outside: the light times the colour of day, mixed with the colour of night; measured on VU1: night + (day * light / 255 - night) * mix */
static const char vs_mixed[] =
    "void main(float3 aPos, float2 aUv, float4 aNrm, float4 aDay, float4 aNight,\n"
    "          uniform float4 uX, uniform float4 uY, uniform float4 uZ, uniform float4 uT, uniform float4 uScale, uniform float4 uFade, uniform float4 uTint,\n"
    "          uniform float4 uNx, uniform float4 uNy, uniform float4 uNz,\n"
    "          uniform float4 uL0, uniform float4 uL1, uniform float4 uL2, uniform float4 uL3, uniform float4 uAmb,\n" FRAGMENT_OUT PLACE
    "    float3 n = aNrm.xyz * uScale.z;\n"
    "    float4 e = max(uNx * n.x + uNy * n.y + uNz * n.z, float4(0.0, 0.0, 0.0, 0.0));\n"
    "    e.x *= 1.0 + aNrm.w * uScale.z;\n"
    "    float3 c = uAmb.xyz + uL0.xyz * e.x + uL1.xyz * e.y + uL2.xyz * e.z + uL3.xyz * e.w;\n"
    "    float4 col = float4(lerp(aNight.xyz, aDay.xyz * saturate(c / 255.0), uScale.w), aNight.w);\n" FADE FIRST_LIGHT "}\n";
/* the shine of streets (scar_draw.c, shine_of): half of it, the fixed factor doubles it. uL1: the eye from the mesh's origin, strength; uL2: near, 1 / range,
   power; uL3: light 0's brightness. %s: what the vertices have, and their alpha */
static const char vs_shine[] =
    "void main(float3 aPos, float2 aUv, %s\n"
    "          uniform float4 uX, uniform float4 uY, uniform float4 uZ, uniform float4 uT, uniform float4 uScale,\n"
    "          uniform float4 uNx, uniform float4 uNy, uniform float4 uNz,\n"
    "          uniform float4 uL0, uniform float4 uL1, uniform float4 uL2, uniform float4 uL3,\n" FRAGMENT_OUT
    "    float3 p = aPos * uScale.x;\n"
    "    oPos = uX * p.x + uY * p.y + uZ * p.z + uT;\n"
    "    oUv = aUv * uScale.y;\n"
    "    float3 v = float3(uL1.x - p.x, uL1.y, uL1.z - p.z);\n"
    "    float away = length(v);\n"
    "    float s = max(dot(v, float3(-uNx.x, uNy.x, -uNz.x)) / away, 0.0001);\n"
    "    s = pow(s, uL2.z) * uL1.w * (1.0 - saturate((away - uL2.x) * uL2.y)) * %s;\n"
    "    float y = max(dot(aNrm.xyz, float3(uNx.x, uNy.x, uNz.x)) * uScale.z, 0.0) * (uL3.x + uL3.y + uL3.z);\n"
    "    y = uL3.w > 0.5 ? 0.5 : y < 128.0 ? y / 256.0 : 0.0;\n"
    "    oCol = float4(saturate(uL0.xyz * s / 255.0) * y, 128.0 / 255.0);\n}\n";
/* 255 / 128 and 255 * 255 / (128 * 128): in the game's colours and alphas 128 is one */
static const char fs_format[] =
    "float4 main(float2 oUv : TEXCOORD0, float4 oCol : COLOR, uniform sampler2D uTex, uniform float4 uPar) : COLOR\n"
    "{\n"
    "    float4 t = tex2D(uTex, oUv);\n"
    "    float a = t.a * oCol.a * 3.96881;\n"
    "    float3 c = saturate(t.rgb * oCol.rgb * 1.9921875);\n"
    "    %s\n"
    "    return %s;\n"
    "}\n";

/* the sea: the sky by the cover, and the foam on it */
static const char fs_sea[] =
    "float4 main(float2 oUv : TEXCOORD0, float3 oLook : TEXCOORD1, float4 oCol : COLOR, uniform sampler2D uSky, uniform sampler2D uFoamTex) : COLOR\n"
    "{\n"
    "    float4 t = tex2D(uFoamTex, oUv);\n"
    "    float3 c = saturate(tex2D(uSky, oLook.xy).rgb * oCol.rgb * 1.9921875);\n"
    "    float3 f = saturate(t.rgb * 1.9921875) * min(t.a * oLook.z * 3.96881, 1.9921875);\n"
    "    return float4(c * oCol.a + f, oCol.a);\n"
    "}\n";
/* .. and what shadows of people and bridges take from it: the PS2 leaves its alpha full, and makes the hour's number of that. The cover is in the way above: a pass of its own */
static const char fs_sea_shade[] = "float4 main(uniform float4 uPar) : COLOR\n{\n    return uPar;\n}\n";
/* the surf on a beach, the PS2's third pass over the sea: the foam once more, by the picture's alpha, where strips along the shore have left how much of it there is */
static const char fs_sea_surf[] = "float4 main(float2 oUv : TEXCOORD0, uniform sampler2D uFoamTex) : COLOR\n{\n    return float4(saturate(tex2D(uFoamTex, oUv).rgb * 1.9921875), 1.0);\n}\n";

/* the blind rage: a sheet over the whole picture that reads the picture made so far. The PS2 makes it half as big and lets it grow back: four looks around */
static const char vs_rage[] =
    "void main(float2 aPos, out float4 oPos : POSITION, out float2 oUv : TEXCOORD0, out float4 oAcross : TEXCOORD1, out float4 oDown : TEXCOORD2)\n"
    "{\n"
    "    oPos = float4(aPos * 2.0 - 1.0, 0.5, 1.0);\n"
    "    float2 u = float2(aPos.x, 1.0 - aPos.y);\n"
    "    oUv = u;\n"
    "    oAcross = float4(u.x - 1.1 / 960.0, u.y, u.x + 1.1 / 960.0, u.y);\n"
    "    oDown = float4(u.x, u.y - 1.1 / 544.0, u.x, u.y + 1.1 / 544.0);\n"
    "}\n";
static const char fs_rage[] =
    "float4 main(float2 oUv : TEXCOORD0, float4 oAcross : TEXCOORD1, float4 oDown : TEXCOORD2, uniform sampler2D uPicture, uniform float4 uTone, uniform float4 uSlope, uniform float4 uFall) : COLOR\n"
    "{\n"
    "    float4 p = tex2D(uPicture, oUv);\n"
    "    float3 s = (tex2D(uPicture, oAcross.xy).rgb + tex2D(uPicture, oAcross.zw).rgb + tex2D(uPicture, oDown.xy).rgb + tex2D(uPicture, oDown.zw).rgb) * 0.25;\n"
    "    float l = dot(s, float3(0.256, 0.642, 0.131)) - 0.0129;\n"
    "    float a = dot(s, float3(0.69, 0.03, 0.36)) - 0.0294;\n"
    "    float g = lerp(a, p.g, uFall.y);\n"
    "    float3 c = saturate(uTone.rgb + uSlope.rgb * l + s * uTone.w) - max(uSlope.w - uFall.x * g, 0.0);\n"
    "    return float4(saturate(c * 1.9921875), p.a);\n"
    "}\n";

static uint32_t bone_n = SCAR_BONES;   /* those the mesh being drawn has */
enum {PLAIN, LIT, SHINE, SKINNED, MIXED, MIXED_SHINE, WOUNDED, FORMS};         /* from SKINNED on the vertices are ScarSkinVertex */
static SceGxmVertexProgram *vprog[FORMS];
#define BLENDS 11                       /* ScarItem.blend; then: lit and not blending, the sheet over the shadows of people */
#define LIT_WHOLE 7
#define DARKER 8
#define OVER 9                         /* as 1, before the shadows of people: what covers all of the point leaves an alpha of 0, no shadow, not a black one */
/* as OVER, for what the PS2 marks as whole (ScarItem.full: leaves, sunshades): the least that a shadow takes should be left there, from 20 to 43 by the hour. No blending writes
   a number of its own, but what was there x (1 - what was there) comes near it: 0.13 to 0.25 for all that the ground and the walls have. (The sky has 0, and keeps it) */
#define WHOLE_OVER 10
/* before it lays its shadows the PS2 makes one number, by the hour, of an alpha of 0 and of one from 128 on (scenery that is not lit, or fully): uPar.z in the place of a
   full alpha, uPar.w of none; uPar.y: from where on it is full. Scenery that light 0 does not reach is not "none": VU1 leaves 1 of 128 there (FIRST_LIGHT), and a
   shadow takes next to nothing from it. With 0, walls turned away from the sun had shadows that the PS2 does not show. People do have 0 there, but the
   PS2 draws them after the step that looks for it: no shadow either, and the same 1 stands for it here (vs_skin) */
#define ALPHA "(a > uPar.y ? uPar.z : a < 0.0076 ? uPar.w : a)"
/* --gpu-half 1: a second set of the scenery's fragment programs, that reckons in numbers of 16 bits: the GPU does four of them where it does one or two of 32. A
   colour may come out 1 of 255 off (1 pair of texture and vertex in 40); where to look the texture up stays in 32. Without it, or if it does not compile, the first */
int scar_be_half;
static int halved;                     /* the set in use */
static struct { SceGxmFragmentProgram *prog[FORMS][BLENDS][2][4]; const SceGxmProgramParameter *par[BLENDS][2]; unsigned tex[BLENDS][2]; } paint_set[2];
#define fprog paint_set[halved].prog      /* .. [cut][mask] */
#define u_par paint_set[halved].par
#define u_tex paint_set[halved].tex
static const SceGxmProgramParameter *u_v[FORMS][13], *u_fade[FORMS], *u_tint[FORMS], *u_bone[2], *u_wound;
enum {SEA_X, SEA_Y, SEA_Z, SEA_T, SEA_WAVE, SEA_GRID, SEA_GRID2, SEA_RIGHT, SEA_UP, SEA_AHEAD, SEA_FROM, SEA_LEVEL, SEA_FAR, SEA_COLOUR, SEA_SHINE, SEA_SUN, SEA_FOAM, SEA_NAMES};
static struct {
    SceGxmVertexProgram *vs;
    SceGxmFragmentProgram *fs, *shade, *surf_fs;
    const SceGxmProgramParameter *u[SEA_NAMES], *par;
    unsigned sky, foam, surf_foam;
    SceGxmRenderTarget *target;        /* the sky it mirrors, a picture of its own */
    SceGxmColorSurface surf;
    SceGxmTexture tex;
    uint64_t made;                     /* the frame it was drawn in, + 1 */
    int on;
} sea;
static struct {
    SceGxmVertexProgram *vs;
    SceGxmFragmentProgram *fs;
    const SceGxmProgramParameter *tone, *slope, *fall;
    unsigned tex;
    SceGxmRenderTarget *target;        /* a frame with the rage is two scenes: this is for the second */
    int on;
} rage;
#define SKY_EVERY 8                    /* frames: the clouds are slow, and a scene of its own costs the GPU time */

static const SceGxmProgramParameter *param(const SceGxmProgram *p, const char *name) { return sceGxmProgramFindParameterByName(p, name); }

#define TRY(what, call) do { int e_ = (call); if (e_ < 0) { LOG("DRAW: %s failed: %08x\n", what, (unsigned)e_); return 0; } } while (0)

/* "float" becomes "half", but for the texture's place; the numbers of the draw are turned once. What stands at the limit of alpha stays, whichever way it was rounded */
static void half_of(char *to, size_t room, const char *from)
{
    size_t n = 0;
    int body = 0;
    while (*from && n + 48 < room) {
        if (!body && !strncmp(from, "{\n", 2)) { n += (size_t)sprintf(to + n, "{\n    half4 hPar = half4(uPar);\n"); from += 2; body = 1; }
        else if (!strncmp(from, "uniform float4", 14) || !strncmp(from, "float2 oUv", 10)) { const size_t w = *from == 'u' ? 14 : 10; memcpy(to + n, from, w); n += w; from += w; }
        else if (!strncmp(from, "float", 5)) { memcpy(to + n, "half", 4); n += 4; from += 5; }
        else if (body && !strncmp(from, "< uPar.x", 8)) { n += (size_t)sprintf(to + n, "< hPar.x - 0.1"); from += 8; }
        else if (body && !strncmp(from, "uPar", 4)) { memcpy(to + n, "hPar", 4); n += 4; from += 4; }
        else to[n++] = *from++;
    }
    to[n] = 0;
}
static int fragments(SceGxmProgram *const vs[FORMS], int half);
static int shaders(void)
{
    static const char *const v_names[13] = {"uX", "uY", "uZ", "uT", "uScale", "uNx", "uNy", "uNz", "uL0", "uL1", "uL2", "uL3", "uAmb"};
    static const char *const a_names[FORMS][5] = {{"aPos", "aUv", "aCol"}, {"aPos", "aUv", "aCol"}, {"aPos", "aUv", "aNrm"}, {"aPos", "aUv", "aNrm", "aBone", "aWgt"},
                                                 {"aPos", "aUv", "aNrm", "aDay", "aNight"}, {"aPos", "aUv", "aNrm", "aDay"}, {"aPos", "aUv", "aNrm", "aBone", "aWgt"}};
    static const int a_count[FORMS] = {3, 3, 3, 5, 5, 4, 5};
    char shine[2][sizeof vs_shine + 64], skin[2][sizeof vs_skin + 160];
    snprintf(skin[0], sizeof skin[0], vs_skin, "", "clamp(dot(uL0.xyz, float3(0.299, 0.587, 0.114)) * e.x * uL0.w / 255.0, 1.0 / 255.0, 1.0)", "");
    snprintf(skin[1], sizeof skin[1], vs_skin, " uniform float4 uWound[32],", "(aPos.z < 0.0 ? uWound[int(aBone.x)].x : uWound[int(aBone.x)].y) * 128.0 / 255.0",
             "    oPos.z -= oPos.w * 0.00001;\n");       /* another program than the first pass's: the last bits of the depth may differ */
    snprintf(shine[0], sizeof shine[0], vs_shine, "float4 aNrm,", "1.0");
    snprintf(shine[1], sizeof shine[1], vs_shine, "float4 aNrm, float4 aDay,", "(aDay.w * 1.9921875)");
    SceGxmProgram *vs[FORMS] = {hle_gxm_compile(vs_plain, 0, "scenery"), hle_gxm_compile(vs_lit, 0, "lit scenery"), hle_gxm_compile(shine[0], 0, "shine"),
                                 hle_gxm_compile(skin[0], 0, "people"), hle_gxm_compile(vs_mixed, 0, "day and night"), hle_gxm_compile(shine[1], 0, "shine"),
                                 hle_gxm_compile(skin[1], 0, "blood on people")};
    for (int l = 0; l < FORMS; l++) {
        const int parts = a_count[l], shines = l == SHINE || l == MIXED_SHINE;
        if (!vs[l] && shines) { LOG("DRAW: the shine of streets has no shader: not drawn\n"); continue; }
        if (!vs[l] && l == WOUNDED) { LOG("DRAW: the blood on clothes has no shader: not drawn\n"); continue; }
        if (!vs[l]) return 0;
        SceGxmShaderPatcherId id = hle_gxm_register(vs[l]);
        if (!id) return 0;
        SceGxmVertexAttribute at[5];
        memset(at, 0, sizeof at);
        for (int i = 0; i < parts; i++) {
            const SceGxmProgramParameter *q = param(vs[l], a_names[l][i]);
            if (!q) { LOG("DRAW: the shader has no %s\n", a_names[l][i]); return 0; }
            at[i].offset = i ? 4 * i + 4 : 0;
            at[i].format = i < 2 ? SCE_GXM_ATTRIBUTE_FORMAT_S16 : i == 3 && (l == SKINNED || l == WOUNDED) ? SCE_GXM_ATTRIBUTE_FORMAT_U8 : i == 2 && l ? SCE_GXM_ATTRIBUTE_FORMAT_S8 : SCE_GXM_ATTRIBUTE_FORMAT_U8N;
            at[i].componentCount = i == 0 ? 3 : i == 1 ? 2 : 4;
            at[i].regIndex = (uint16_t)sceGxmProgramParameterGetResourceIndex(q);
        }
        const SceGxmVertexStream s = {l >= SKINNED ? sizeof(ScarSkinVertex) : sizeof(ScarVertex), SCE_GXM_INDEX_SOURCE_INDEX_16BIT};
        TRY("vertex program", sceGxmShaderPatcherCreateVertexProgram(hle_gxm_patcher, id, at, parts, &s, 1, &vprog[l]));
        for (int k = 0; k < 13; k++) {
            u_v[l][k] = param(vs[l], v_names[k]);
            if (!u_v[l][k] && (l || k < 5) && !(shines && k == 12)) { LOG("DRAW: the shader has no %s\n", v_names[k]); return 0; }
        }
    }
    for (int l = 0; l < FORMS; l++) if (vs[l] && l != SKINNED && l != WOUNDED && l != SHINE && l != MIXED_SHINE && (!(u_fade[l] = param(vs[l], "uFade")) || !(u_tint[l] = param(vs[l], "uTint")))) { LOG("DRAW: the shader has no uFade or uTint\n"); return 0; }
    if (vs[WOUNDED] && (!(u_bone[1] = param(vs[WOUNDED], "uBone")) || !(u_wound = param(vs[WOUNDED], "uWound")))) { LOG("DRAW: the shader has no uBone or uWound\n"); return 0; }
    if (!(u_bone[0] = param(vs[SKINNED], "uBone"))) { LOG("DRAW: the shader has no uBone\n"); return 0; }
    if (!fragments(vs, 0)) return 0;
    if (scar_be_half) { halved = 1; if (!fragments(vs, 1)) halved = 0; LOG("DRAW: fragment programs of %d bits\n", halved ? 16 : 32); }
    return 1;
}

static int fragments(SceGxmProgram *const vs[FORMS], int half)
{
    static const char *const result[BLENDS] = {"float4(c, " ALPHA ")", "float4(c, saturate(a))", "float4(c * uPar.y, saturate(a))", "float4(c * saturate(a), saturate(a))",
                                               "float4(c * uPar.y, saturate(a))", "float4(c * uPar.y, saturate(a))", "saturate(a) * uPar.yyyy",
                                               "float4(c, " ALPHA ")", "float4(c, saturate(a))", "float4(c, saturate(a))", "float4(c, saturate(a))"};
    for (int k = 0; k < BLENDS; k++)
        for (int cut = 0; cut < 2; cut++) {
            char src[1024];
            snprintf(src, sizeof src, fs_format, !cut ? "" : k == LIT_WHOLE ? "if (t.a * 255.0 < uPar.x) discard;" : "if (a * 128.0 < uPar.x) discard;", result[k]);
            char small[sizeof src + 128];
            if (half) half_of(small, sizeof small, src);
            SceGxmProgram *fs = hle_gxm_compile(half ? small : src, 1, "scenery");
            SceGxmShaderPatcherId id = fs ? hle_gxm_register(fs) : NULL;
            if (!id) return 0;
            SceGxmBlendInfo b;
            memset(&b, 0, sizeof b);
            /* what is written to the alpha is the draw's own, never blended, as the GS does; a shadow takes from both */
            b.colorFunc = k == 0 || k == LIT_WHOLE ? SCE_GXM_BLEND_FUNC_NONE : k == 3 || k == 4 ? SCE_GXM_BLEND_FUNC_REVERSE_SUBTRACT : SCE_GXM_BLEND_FUNC_ADD;
            b.colorSrc = k == DARKER ? SCE_GXM_BLEND_FACTOR_ZERO : k == 1 || k >= OVER ? SCE_GXM_BLEND_FACTOR_SRC_ALPHA : k == 5 ? SCE_GXM_BLEND_FACTOR_DST_ALPHA : k == 6 ? SCE_GXM_BLEND_FACTOR_ZERO : SCE_GXM_BLEND_FACTOR_ONE;
            b.colorDst = k == DARKER ? SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_ALPHA : k == 0 || k == LIT_WHOLE ? SCE_GXM_BLEND_FACTOR_ZERO : k == 1 || k >= OVER ? SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : k == 6 ? SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_COLOR : SCE_GXM_BLEND_FACTOR_ONE;
            b.alphaFunc = k == 0 || k == LIT_WHOLE ? SCE_GXM_BLEND_FUNC_NONE : k == 6 ? SCE_GXM_BLEND_FUNC_REVERSE_SUBTRACT : SCE_GXM_BLEND_FUNC_ADD;
            b.alphaSrc = k >= DARKER ? SCE_GXM_BLEND_FACTOR_ZERO : SCE_GXM_BLEND_FACTOR_ONE;
            b.alphaDst = k == 6 ? SCE_GXM_BLEND_FACTOR_ONE : k == OVER ? SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : k == WHOLE_OVER ? SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_ALPHA : SCE_GXM_BLEND_FACTOR_ZERO;
            for (int mask = 0; mask < 4; mask++) {
                if (mask == 3 && (k || cut)) continue;
                if (mask == 2 && k > 1 && k != LIT_WHOLE) continue;                      /* never asked for: scar_be_frame falls back on 0 */
                b.colorMask = mask == 0 || k == DARKER ? SCE_GXM_COLOR_MASK_ALL : mask == 3 ? SCE_GXM_COLOR_MASK_NONE : mask == 2 ? SCE_GXM_COLOR_MASK_A : SCE_GXM_COLOR_MASK_R | SCE_GXM_COLOR_MASK_G | SCE_GXM_COLOR_MASK_B;
                for (int l = 0; l < FORMS; l++) if (vs[l])
                    TRY("fragment program", sceGxmShaderPatcherCreateFragmentProgram(hle_gxm_patcher, id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE,
                                                                                     (k && k != LIT_WHOLE) || mask ? &b : NULL, vs[l], &fprog[l][k][cut][mask]));
            }
            u_par[k][cut] = param(fs, "uPar");
            const SceGxmProgramParameter *t = param(fs, "uTex");
            if (!t) { LOG("DRAW: the shader has no uTex\n"); return 0; }
            u_tex[k][cut] = sceGxmProgramParameterGetResourceIndex(t);
        }
    return 1;
}

/* ------------------------------------------------------------------ start */
static int picture_start(int i)
{
    SceUID id;
    void *p = hle_gxm_mem_alloc_named(CDRAM, W * H * 4, &id, "scar picture");
    if (!p) return 0;
    memset(p, 0, W * H * 4);
    picture_mem[i] = p;
    TRY("colour surface", sceGxmColorSurfaceInit(&surf[i], SCE_GXM_COLOR_FORMAT_A8B8G8R8, SCE_GXM_COLOR_SURFACE_LINEAR,
                                                 SCE_GXM_COLOR_SURFACE_SCALE_NONE, SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, W, H, W, p));
    TRY("picture", sceGxmTextureInitLinear(&picture[i], p, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, W, H, 0));
    return 1;
}
/* 0: there is no sea, only its floor */
static int sea_start(void)
{
    static const char *const names[SEA_NAMES] = {"uX", "uY", "uZ", "uT", "uWave", "uGrid", "uGrid2", "uRight", "uUp", "uAhead", "uFrom", "uLevel", "uFar", "uColour", "uShine", "uSun", "uFoam"};
    SceGxmProgram *vs = hle_gxm_compile(vs_sea, 0, "sea"), *fs = vs ? hle_gxm_compile(fs_sea, 1, "sea") : NULL;
    SceGxmShaderPatcherId v = fs ? hle_gxm_register(vs) : NULL, f = v ? hle_gxm_register(fs) : NULL;
    if (!f) return 0;
    for (int k = 0; k < SEA_NAMES; k++) if (!(sea.u[k] = param(vs, names[k]))) { LOG("DRAW: the sea's shader has no %s\n", names[k]); return 0; }
    const SceGxmProgramParameter *pos = param(vs, "aPos"), *sky = param(fs, "uSky"), *foam = param(fs, "uFoamTex");
    if (!pos || !sky || !foam) return 0;
    sea.sky = sceGxmProgramParameterGetResourceIndex(sky);
    sea.foam = sceGxmProgramParameterGetResourceIndex(foam);
    const SceGxmVertexAttribute at = {0, 0, SCE_GXM_ATTRIBUTE_FORMAT_S16, 3, (uint16_t)sceGxmProgramParameterGetResourceIndex(pos)};
    const SceGxmVertexStream s = {sizeof(ScarVertex), SCE_GXM_INDEX_SOURCE_INDEX_16BIT};
    TRY("the sea's vertex program", sceGxmShaderPatcherCreateVertexProgram(hle_gxm_patcher, v, &at, 1, &s, 1, &sea.vs));
    SceGxmBlendInfo b;
    memset(&b, 0, sizeof b);
    b.colorMask = SCE_GXM_COLOR_MASK_R | SCE_GXM_COLOR_MASK_G | SCE_GXM_COLOR_MASK_B;
    b.colorFunc = b.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
    b.colorSrc = b.alphaSrc = SCE_GXM_BLEND_FACTOR_ONE;
    b.colorDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    b.alphaDst = SCE_GXM_BLEND_FACTOR_ZERO;
    TRY("the sea's fragment program", sceGxmShaderPatcherCreateFragmentProgram(hle_gxm_patcher, f, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE, &b, vs, &sea.fs));
    SceGxmProgram *flat = hle_gxm_compile(fs_sea_shade, 1, "sea's shade");
    if (flat && (f = hle_gxm_register(flat)) && (sea.par = param(flat, "uPar"))) {
        b.colorMask = SCE_GXM_COLOR_MASK_A;
        b.colorDst = SCE_GXM_BLEND_FACTOR_ZERO;
        if (sceGxmShaderPatcherCreateFragmentProgram(hle_gxm_patcher, f, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE, &b, vs, &sea.shade) < 0) sea.shade = NULL;
    }
    SceGxmProgram *white_water = sea.shade ? hle_gxm_compile(fs_sea_surf, 1, "surf") : NULL;
    const SceGxmProgramParameter *its = white_water ? param(white_water, "uFoamTex") : NULL;
    if (its && (f = hle_gxm_register(white_water))) {
        b.colorMask = SCE_GXM_COLOR_MASK_R | SCE_GXM_COLOR_MASK_G | SCE_GXM_COLOR_MASK_B;
        b.colorSrc = SCE_GXM_BLEND_FACTOR_DST_ALPHA;
        b.colorDst = SCE_GXM_BLEND_FACTOR_ONE;
        sea.surf_foam = sceGxmProgramParameterGetResourceIndex(its);
        if (sceGxmShaderPatcherCreateFragmentProgram(hle_gxm_patcher, f, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE, &b, vs, &sea.surf_fs) < 0) sea.surf_fs = NULL;
    }
    SceUID id;
    void *p = hle_gxm_mem_alloc_named(CDRAM, SCAR_SKY_SIZE * SCAR_SKY_SIZE * 4, &id, "scar mirrored sky");
    if (!p) return 0;
    memset(p, 0, SCAR_SKY_SIZE * SCAR_SKY_SIZE * 4);
    SceGxmRenderTargetParams rp;
    memset(&rp, 0, sizeof rp);
    rp.width = rp.height = SCAR_SKY_SIZE;
    rp.scenesPerFrame = 1;
    rp.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
    rp.driverMemBlock = -1;
    TRY("the sky's target", sceGxmCreateRenderTarget(&rp, &sea.target));
    TRY("the sky's surface", sceGxmColorSurfaceInit(&sea.surf, SCE_GXM_COLOR_FORMAT_A8B8G8R8, SCE_GXM_COLOR_SURFACE_LINEAR, SCE_GXM_COLOR_SURFACE_SCALE_NONE,
                                                    SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, SCAR_SKY_SIZE, SCAR_SKY_SIZE, SCAR_SKY_SIZE, p));
    TRY("the sky's picture", sceGxmTextureInitLinear(&sea.tex, p, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, SCAR_SKY_SIZE, SCAR_SKY_SIZE, 0));
    sceGxmTextureSetMinFilter(&sea.tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&sea.tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetUAddrMode(&sea.tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(&sea.tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
    return 1;
}

/* 0: the blind rage does not change the picture */
static int rage_start(void)
{
    SceGxmProgram *vs = hle_gxm_compile(vs_rage, 0, "rage"), *fs = vs ? hle_gxm_compile(fs_rage, 1, "rage") : NULL;
    SceGxmShaderPatcherId v = fs ? hle_gxm_register(vs) : NULL, f = v ? hle_gxm_register(fs) : NULL;
    if (!f) return 0;
    const SceGxmProgramParameter *pos = param(vs, "aPos"), *tex = param(fs, "uPicture");
    if (!pos || !tex || !(rage.tone = param(fs, "uTone")) || !(rage.slope = param(fs, "uSlope")) || !(rage.fall = param(fs, "uFall"))) return 0;
    rage.tex = sceGxmProgramParameterGetResourceIndex(tex);
    const SceGxmVertexAttribute at = {0, 0, SCE_GXM_ATTRIBUTE_FORMAT_S16, 2, (uint16_t)sceGxmProgramParameterGetResourceIndex(pos)};
    const SceGxmVertexStream s = {sizeof(ScarVertex), SCE_GXM_INDEX_SOURCE_INDEX_16BIT};
    TRY("the rage's vertex program", sceGxmShaderPatcherCreateVertexProgram(hle_gxm_patcher, v, &at, 1, &s, 1, &rage.vs));
    TRY("the rage's fragment program", sceGxmShaderPatcherCreateFragmentProgram(hle_gxm_patcher, f, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE, NULL, vs, &rage.fs));
    SceGxmRenderTargetParams rp;
    memset(&rp, 0, sizeof rp);
    rp.width = W;
    rp.height = H;
    rp.scenesPerFrame = 1;
    rp.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
    rp.driverMemBlock = -1;
    TRY("the rage's target", sceGxmCreateRenderTarget(&rp, &rage.target));
    return picture_start(PICTURES - 1);
}

static ScarVertex *sheet;
static uint16_t *sheet_i;

static int start(void)
{
    SceUID id;
    if (!hle_gxm_init()) { LOG("DRAW: no GPU: nothing will be drawn\n"); return 0; }
    video_mem = hle_gxm_mem_alloc_named(CDRAM, VIDEO_BYTES, &id, "scar textures");
    main_mem = hle_gxm_mem_alloc_named(MAIN, MAIN_BYTES, &id, "scar meshes");
    frame_mem = hle_gxm_mem_alloc_named(MAIN, FRAME_BYTES * FRAMES, &id, "scar frame meshes");
    void *z = hle_gxm_mem_alloc_named(MAIN, W * H * 4, &id, "scar depth");
    uint8_t *own = hle_gxm_mem_alloc_named(MAIN, 4096, &id, "scar sheet");
    seen_mem = hle_gxm_mem_alloc_named(MAIN, 4096, &id, "scar counters");
    if (!video_mem || !main_mem || !frame_mem || !z || !own || !seen_mem) return 0;
    _Static_assert(FRAMES * CORES * SEEN_STEP <= 4096 && 8 * SCAR_FLARES <= SEEN_STEP, "room for the counters");
    memset(seen_mem, 0, 4096);
    scar_pool_start(&pool[1], VIDEO_BYTES);
    scar_pool_start(&pool[0], MAIN_BYTES);
    SceGxmRenderTargetParams rp;
    memset(&rp, 0, sizeof rp);
    rp.width = W;
    rp.height = H;
    rp.scenesPerFrame = 1;
    rp.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
    rp.driverMemBlock = -1;
    TRY("render target", sceGxmCreateRenderTarget(&rp, &target));
    TRY("depth surface", sceGxmDepthStencilSurfaceInit(&depth, SCE_GXM_DEPTH_STENCIL_FORMAT_S8D24, SCE_GXM_DEPTH_STENCIL_SURFACE_TILED, W, z, NULL));
    for (int i = 0; i < 2; i++) if (!picture_start(i)) return 0;
    if ((done_at = sceGxmGetNotificationRegion())) { done_at += 100; *done_at = 0; }      /* (128 words of PS2RC's, which uses none) */
    sheet = (ScarVertex *)own;
    sheet_i = (uint16_t *)(own + 1024);
    uint32_t *w8 = (uint32_t *)(own + 2048);
    for (int i = 0; i < 4; i++) {
        sheet[i] = (ScarVertex){{(int16_t)(i & 1), (int16_t)(i >> 1), 0, 0}, {0, 0}, {0, 0, 0, 128}};
        sheet_i[i] = (uint16_t)i;
    }
    for (int i = 0; i < 64; i++) w8[i] = 0x80808080u;
    TRY("white texture", sceGxmTextureInitLinear(&white, w8, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, 8, 8, 0));
    const SceInt64 t = sceKernelGetProcessTimeWide();
    if (!shaders()) { LOG("DRAW: the shaders are not usable: nothing will be drawn\n"); return 0; }
    if (!(rage.on = rage_start())) LOG("DRAW: the blind rage has no shader, or no memory: not drawn\n");
    if (!(sea.on = sea_start())) LOG("DRAW: the sea has no shader: not drawn\n");
    LOG("DRAW: the Vita's GPU draws the scenery (shaders ready in %d ms)\n", (int)((sceKernelGetProcessTimeWide() - t) / 1000));
    return 1;
}

static int up(void)
{
    if (!state) state = start() ? 1 : -1;
    return state > 0;
}

/* ------------------------------------------------------------------ memory */
static void *take(uint8_t *base, size_t *at, size_t cap, size_t *top, size_t n)
{
    n = (n + 63) & ~(size_t)63;
    if (n > cap - *at) return NULL;
    void *p = base + *at;
    *at += n;
    if (*at > *top) *top = *at;
    return p;
}
void *scar_be_alloc(int video, size_t n)
{
    if (!up()) { scar_draw_on = 0; return NULL; }                     /* no GPU: the game goes on without a picture */
    const size_t at = scar_pool_take(&pool[video != 0], n);
    return at == SCAR_POOL_NONE ? NULL : (video ? video_mem : main_mem) + at;
}
void scar_be_free(int video, void *p, size_t n) { if (p && state > 0) scar_pool_give(&pool[video != 0], (size_t)((uint8_t *)p - (video ? video_mem : main_mem)), n, pool_frame); }
unsigned scar_be_room(int video) { return state > 0 ? (unsigned)((uint64_t)pool[video != 0].left * 100 / pool[video != 0].cap) : 100; }
void *scar_be_alloc_frame(size_t n)
{
    if (!up()) return scar_be_alloc(0, n);
#ifdef SCAR_BESIDE
    static char held;                                                 /* --beside-halves: two threads take from it */
    while (__atomic_test_and_set(&held, __ATOMIC_ACQUIRE)) scar_beside_rest();
#endif
    void *const p = take(frame_mem + frame_k * FRAME_BYTES, &frame_at, FRAME_BYTES, &frame_top, n);
#ifdef SCAR_BESIDE
    __atomic_clear(&held, __ATOMIC_RELEASE);
#endif
    return p;
}
/* textures that wait for their smaller sizes: the game's thread puts them in, whoever draws makes a few after each frame */
static ScarTexture *late[1024];
static unsigned late_in, late_out;
static uint64_t n_smaller;
static void late_some(void)
{
    const SceInt64 t0 = sceKernelGetProcessTimeWide();
    while (late_out != __atomic_load_n(&late_in, __ATOMIC_ACQUIRE) && sceKernelGetProcessTimeWide() - t0 < 4000) {
        ScarTexture *t = late[late_out % 1024];
        late_out++;
        if (t->bad || t->levels < 2) continue;
        scar_draw_smaller(t);
        SceGxmTexture g;
        memset(&g, 0, sizeof g);
        if (sceGxmTextureInitLinear(&g, t->px, SCE_GXM_TEXTURE_FORMAT_P8_ABGR, t->w, t->h, t->levels) < 0) continue;
        sceGxmTextureSetPalette(&g, t->pal);
        sceGxmTextureSetMinFilter(&g, SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetMagFilter(&g, SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetMipFilter(&g, SCE_GXM_TEXTURE_MIP_FILTER_DISABLED);      /* the nearest size: half the cost of mixing two */
        sceGxmTextureSetLodBias(&g, (unsigned)(31 - (t->holes ? 2 * scar_draw_sharp > 31 ? 31 : 2 * scar_draw_sharp : scar_draw_sharp)));      /* 31: none, eighths of a size. Leaves and fences become smears sooner than walls */
        sceGxmTextureSetUAddrMode(&g, SCE_GXM_TEXTURE_ADDR_REPEAT);
        sceGxmTextureSetVAddrMode(&g, SCE_GXM_TEXTURE_ADDR_REPEAT);
        memcpy(t->gpu, &g, sizeof g);
        n_smaller++;
    }
}
void scar_be_reset(void)
{
    scar_be_wait();
    late_out = late_in;
    if (state > 0) { scar_beside_gpu(1); hle_gxm_finish(); scar_beside_gpu(0); }
    scar_pool_start(&pool[1], VIDEO_BYTES);
    scar_pool_start(&pool[0], MAIN_BYTES);
}
void scar_be_texture(ScarTexture *t)
{
    _Static_assert(sizeof(SceGxmTexture) <= sizeof t->gpu, "the texture's own words");
    _Static_assert(SCAR_POOL_WAIT > FRAMES, "nothing given up is still being read");
    if (state <= 0) return;
    SceGxmTexture g;
    memset(&g, 0, sizeof g);
    const int e = sceGxmTextureInitLinear(&g, t->px, SCE_GXM_TEXTURE_FORMAT_P8_ABGR, t->w, t->h, 0);
    if (e < 0) { t->bad = 1; if (n_failed++ < 8) LOG("DRAW: texture %u x %u: %08x\n", t->w, t->h, (unsigned)e); return; }
    sceGxmTextureSetPalette(&g, t->pal);
    sceGxmTextureSetMinFilter(&g, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&g, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetUAddrMode(&g, SCE_GXM_TEXTURE_ADDR_REPEAT);
    sceGxmTextureSetVAddrMode(&g, SCE_GXM_TEXTURE_ADDR_REPEAT);
    memcpy(t->gpu, &g, sizeof g);
    if (t->levels > 1 && late_in - __atomic_load_n(&late_out, __ATOMIC_ACQUIRE) < 1024) { late[late_in % 1024] = t; __atomic_store_n(&late_in, late_in + 1, __ATOMIC_RELEASE); }
}

/* ------------------------------------------------------------------ a frame */
static void depth_state(SceGxmDepthFunc f, int write)
{
    sceGxmSetFrontDepthFunc(hle_gxm_ctx, f);
    sceGxmSetFrontDepthWriteEnable(hle_gxm_ctx, write ? SCE_GXM_DEPTH_WRITE_ENABLED : SCE_GXM_DEPTH_WRITE_DISABLED);
}

static int one(int lit, int k, int cut, const float m[4][4], const float scale[4], const float fade[4], const float tint[4], const float par[4], const float (*light)[4],
               const float (*bones)[4], const uint32_t *wounds, const SceGxmTexture *t, const void *v, SceGxmPrimitiveType type, const uint16_t *i, uint32_t n)
{
    void *u;
    int e = sceGxmReserveVertexDefaultUniformBuffer(hle_gxm_ctx, &u);
    if (e < 0) return refuse(0, e);
    for (int j = 0; j < 4; j++) sceGxmSetUniformDataF(u, u_v[lit][j], 0, 4, m[j]);
    sceGxmSetUniformDataF(u, u_v[lit][4], 0, 4, scale);
    if (u_fade[lit]) {
        sceGxmSetUniformDataF(u, u_fade[lit], 0, 4, fade);
        sceGxmSetUniformDataF(u, u_tint[lit], 0, 4, tint);
    }
    if (lit) for (int j = 0; j < 8; j++) if (u_v[lit][5 + j]) sceGxmSetUniformDataF(u, u_v[lit][5 + j], 0, 4, light[j]);
    if (bones) {
        const uint32_t many = bone_n < SCAR_BONES ? bone_n : SCAR_BONES;
        sceGxmSetUniformDataF(u, u_bone[lit == WOUNDED], 0, many * 3 * 4, bones[0]);
        if (lit == WOUNDED) {
            float w[SCAR_BONES][4];
            for (uint32_t b = 0; b < many; b++) { w[b][0] = wounds[0] >> b & 1; w[b][1] = wounds[1] >> b & 1; w[b][2] = w[b][3] = 0; }
            sceGxmSetUniformDataF(u, u_wound, 0, many * 4, w[0]);
        }
    }
    const SceGxmProgramParameter *const p = u_par[k][cut];
    if (p) {
        if ((e = sceGxmReserveFragmentDefaultUniformBuffer(hle_gxm_ctx, &u)) < 0) return refuse(1, e);
        sceGxmSetUniformDataF(u, p, 0, 4, par);
    }
    sceGxmSetFragmentTexture(hle_gxm_ctx, u_tex[k][cut], t);
    sceGxmSetVertexStream(hle_gxm_ctx, 0, v);
    if ((e = sceGxmDraw(hle_gxm_ctx, type, SCE_GXM_INDEX_FORMAT_U16, i, n)) < 0) return refuse(2, e);
    return 1;
}

static void placed(const ScarItem *t, float o[4][4])                 /* camera to clip; the mesh's origin goes into the last row */
{
    const float *const org = t->mesh->origin;
    for (int i = 0; i < 4; i++) {
        const float *a = t->cam[i];
        const float b[3] = {i < 3 ? 0 : org[0], i < 3 ? 0 : org[1], i < 3 ? 0 : org[2]};
        float c[4];
        for (int j = 0; j < 4; j++) c[j] = a[j] + b[0] * t->cam[0][j] + b[1] * t->cam[1][j] + b[2] * t->cam[2][j];
        for (int j = 0; j < 4; j++) o[i][j] = c[0] * t->clip[0][j] + c[1] * t->clip[1][j] + c[2] * t->clip[2][j] + c[3] * t->clip[3][j];
    }
}

/* the whole mesh beyond one edge of the picture, or behind the eye: the box around its batches' spheres (the game's own), all eight corners. o: placed, for the wide
   picture. A hundredth of doubt; meshes without a box, and those whose vertices bones move, are drawn */
static int outside(const ScarItem *t, const float o[4][4])
{
    const float *const b = t->mesh->bounds, *const org = t->mesh->origin;
    if (t->mesh->skinned || t->shadow || t->flare || !(b[3] >= b[0] && b[4] >= b[1] && b[5] >= b[2] && (b[3] > b[0] || b[4] > b[1] || b[5] > b[2]))) return 0;
    int out = 31;
    for (int k = 0; k < 8 && out; k++) {
        float p[3];
        for (int j = 0; j < 3; j++) p[j] = (k >> j & 1 ? b[3 + j] + 0.002f * (b[3 + j] - b[j]) : b[j] - 0.002f * (b[3 + j] - b[j])) - org[j];      /* (the vertices of 2 of 2,000 stand 0.1% out of it) */
        float c[4];
        for (int j = 0; j < 4; j++) c[j] = p[0] * o[0][j] + p[1] * o[1][j] + p[2] * o[2][j] + o[3][j];
        const float w = c[3] * 1.01f;
        out &= (c[0] > w) | (c[0] < -w) << 1 | (c[1] > w) << 2 | (c[1] < -w) << 3 | (c[3] < 0) << 4;
    }
    return out != 0;
}

/* the picture of the sky that the sea mirrors: a scene of its own, before the frame's */
static void draw_sky(const ScarItem *it, uint32_t n, const float (*light)[8][4])
{
    const int e = sceGxmBeginScene(hle_gxm_ctx, 0, sea.target, NULL, NULL, NULL, &sea.surf, NULL);
    if (e < 0) { if (n_failed++ < 8) LOG("DRAW: the sky's sceGxmBeginScene: %08x\n", (unsigned)e); return; }
    sea.made = n_frames + 1;
    sceGxmSetDefaultRegionClipAndViewport(hle_gxm_ctx, SCAR_SKY_SIZE, SCAR_SKY_SIZE);
    sceGxmSetViewport(hle_gxm_ctx, SCAR_SKY_SIZE / 2, SCAR_SKY_SIZE / 2, SCAR_SKY_SIZE / 2, -SCAR_SKY_SIZE / 2, 0, 1);
    sceGxmSetCullMode(hle_gxm_ctx, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(hle_gxm_ctx, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontStencilFunc(hle_gxm_ctx, SCE_GXM_STENCIL_FUNC_ALWAYS, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, 0xFF, 0xFF);
    depth_state(SCE_GXM_DEPTH_FUNC_ALWAYS, 0);
    for (uint32_t q = 0; q < n; q++) {
        const ScarItem *t = &it[q];
        const ScarMesh *m = t->mesh;
        if (m->skinned || t->shine || t->shadow || t->flare) continue;
        const int whole = m->lit && !t->blend, blend = whole ? LIT_WHOLE : t->blend, form = m->mixed ? MIXED : m->lit;
        float o[4][4];
        placed(t, o);
        for (int i = 0; i < 4; i++) {                                  /* its 128 x 128 are the upper left corner of the game's 640 x 448 */
            o[i][0] = 5 * o[i][0] + 4 * o[i][3];
            o[i][1] = 3.5f * o[i][1] - 2.5f * o[i][3];
        }
        const float tint[4] = {t->tint[0], t->tint[1], t->tint[2], whole ? 0 : 1}, scale[4] = {m->scale, m->uv_scale, m->normal_scale, t->mix}, par[4] = {t->limit, t->fix, 1, 0};
        sceGxmSetVertexProgram(hle_gxm_ctx, vprog[form]);
        sceGxmSetFragmentProgram(hle_gxm_ctx, fprog[form][blend][t->cut][t->mask == 1]);
        if (!one(form, blend, t->cut, (const float(*)[4])o, scale, t->fade, tint, par, form ? light[t->light] : NULL, NULL, NULL,
                 t->tex ? (const SceGxmTexture *)t->tex->gpu : &white, form >= SKINNED ? (const void *)m->sv : (const void *)m->v, SCE_GXM_PRIMITIVE_TRIANGLES, m->i, m->in)) n_failed++;
    }
    sceGxmEndScene(hle_gxm_ctx, NULL, NULL);
}

/* least: above 0 when shadows of people are laid over it */
static inline const ScarItem *nth(const ScarItem *it, uint32_t q);
static int is_surf(const ScarItem *t)                                 /* a strip along a beach, that only says in the picture's alpha how much surf there is */
{
    return !t->sea && !t->rage && t->mask == 2 && t->blend == 1 && t->on_top && !t->scissored && !t->shadow && !t->flare && !t->mesh->skinned;
}
/* the first "to" draws' strips, into the alpha of the sea alone: its points have 255 in the stencil */
static void surf_strips(const ScarItem *it, uint32_t to)
{
    static const float no_light[8][4];
    depth_state(SCE_GXM_DEPTH_FUNC_ALWAYS, 0);
    sceGxmSetFrontStencilFunc(hle_gxm_ctx, SCE_GXM_STENCIL_FUNC_EQUAL, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, 0xFF, 0xFF);
    for (uint32_t q = 0; q < to; q++) {
        const ScarItem *t = nth(it, q);
        const ScarMesh *m = t->mesh;
        if (!is_surf(t)) continue;
        const int form = m->mixed ? MIXED : m->lit;                   /* (the light is of no use: only the alpha is written) */
        if (!vprog[form]) continue;
        float o[4][4];
        placed(t, o);
        for (int i = 0; i < 4; i++) o[i][0] *= 0.75f;
        const float scale[4] = {m->scale, m->uv_scale, m->normal_scale, t->mix}, par[4] = {t->limit, t->fix, 1, 0}, tint[4] = {1, 1, 1, 1};
        sceGxmSetVertexProgram(hle_gxm_ctx, vprog[form]);
        sceGxmSetFragmentProgram(hle_gxm_ctx, fprog[form][1][t->cut][2]);
        SceGxmTexture tx = t->tex && !t->tex->bad ? *(const SceGxmTexture *)t->tex->gpu : white;
        if (t->clamp & 1) sceGxmTextureSetUAddrMode(&tx, SCE_GXM_TEXTURE_ADDR_CLAMP);
        if (t->clamp & 2) sceGxmTextureSetVAddrMode(&tx, SCE_GXM_TEXTURE_ADDR_CLAMP);
        if (one(form, 1, t->cut, (const float(*)[4])o, scale, t->fade, tint, par, form ? no_light : NULL, NULL, t->wounds, &tx, m->mixed ? (const void *)m->sv : (const void *)m->v,
                SCE_GXM_PRIMITIVE_TRIANGLES, m->i, m->in)) n_calls++; else n_failed++;
    }
}
/* surf: there are strips among the first "to" draws, that were left out until now */
static int draw_sea(const ScarItem *t, float least, const ScarItem *it, uint32_t to, int surf)
{
    const float (*r)[4] = t->sea->row;
    const float *const eye = r[91];
    const double turn = 6.283185307179586;
    float u[SEA_NAMES][4], wave[32][4];
    memset(u, 0, sizeof u);
    memcpy(wave, r[30], sizeof wave);
    for (int k = 0; k < 4; k++) for (int j = 0; j < 4; j++) {
        float (*w)[4] = wave + 8 * k;
        const double at = ((double)w[5][j] * r[17][3] - (double)w[1][j] * eye[0] - (double)w[2][j] * eye[2]) / turn;
        w[5][j] = (float)(at - (double)(int64_t)at);
        w[1][j] /= (float)turn;
        w[2][j] /= (float)turn;
    }
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) u[SEA_X + i][j] = t->clip[i][j] * (j ? 1 : 0.75f);
    const float step = r[16][0] * r[29][0];
    const float grid[4] = {step, r[13][0] * r[29][0] + r[15][0], r[16][0] * r[29][1], r[13][0] * r[29][1] + r[29][2]};
    memcpy(u[SEA_GRID], grid, sizeof grid);
    const float grid2[4] = {r[13][1], r[16][1], r[15][1], r[12][2] - r[11][2]};
    memcpy(u[SEA_GRID2], grid2, sizeof grid2);
    for (int j = 0; j < 3; j++) {
        u[SEA_RIGHT][j] = r[7][j] * r[11][0] / r[11][2];
        u[SEA_UP][j] = r[8][j] * r[11][1] / r[11][2];
        u[SEA_AHEAD][j] = r[9][j];
        u[SEA_FROM][j] = r[10][j] - eye[j];
        u[SEA_COLOUR][j] = r[18][j] / 255;
        u[SEA_SUN][j] = r[90][j];
    }
    u[SEA_FROM][3] = r[11][2];
    const float level[4] = {r[17][1] - eye[1], r[17][0], r[17][2], r[18][3]}, far[4] = {r[19][2], 1 / (r[19][3] - r[19][2]), r[19][1], 0};
    memcpy(u[SEA_LEVEL], level, sizeof level);
    memcpy(u[SEA_FAR], far, sizeof far);
    u[SEA_SHINE][0] = r[89][0];
    u[SEA_SHINE][1] = r[89][3];
    const float foam[4] = {r[28][0] - eye[1], r[28][1] * r[28][3], (eye[0] - t->sea->base[0]) * r[19][1], (eye[2] - t->sea->base[1]) * r[19][1]};
    memcpy(u[SEA_FOAM], foam, sizeof foam);
    void *to_gpu;
    sceGxmSetVertexProgram(hle_gxm_ctx, sea.vs);
    sceGxmSetFragmentProgram(hle_gxm_ctx, sea.fs);
    if (sceGxmReserveVertexDefaultUniformBuffer(hle_gxm_ctx, &to_gpu) < 0) return 0;
    for (int k = 0; k < SEA_NAMES; k++) sceGxmSetUniformDataF(to_gpu, sea.u[k], 0, k == SEA_WAVE ? 128 : 4, k == SEA_WAVE ? wave[0] : u[k]);
    sceGxmSetFragmentTexture(hle_gxm_ctx, sea.sky, &sea.tex);
    sceGxmSetFragmentTexture(hle_gxm_ctx, sea.foam, (const SceGxmTexture *)t->tex->gpu);
    sceGxmSetVertexStream(hle_gxm_ctx, 0, t->mesh->v);
    if (sceGxmDraw(hle_gxm_ctx, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, t->mesh->i, t->mesh->in) < 0) return 0;
    if (surf && sea.surf_fs) {
        /* on the PS2 the strips lie over everything and what they did to the alpha of the land is taken back afterwards. Here they only touch the sea: its points
           are marked in the stencil, and the marks go when the surf is drawn */
        static const float none[4];
        sceGxmSetFrontStencilRef(hle_gxm_ctx, 255);
        sceGxmSetFrontStencilFunc(hle_gxm_ctx, SCE_GXM_STENCIL_FUNC_ALWAYS, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_REPLACE, 0xFF, 0xFF);
        sceGxmSetFragmentProgram(hle_gxm_ctx, sea.shade);
        if (sceGxmReserveFragmentDefaultUniformBuffer(hle_gxm_ctx, &to_gpu) >= 0) {
            sceGxmSetUniformDataF(to_gpu, sea.par, 0, 4, none);
            sceGxmDraw(hle_gxm_ctx, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, t->mesh->i, t->mesh->in);
            surf_strips(it, to);
        }
        depth_state(SCE_GXM_DEPTH_FUNC_LESS_EQUAL, 0);
        sceGxmSetFrontStencilFunc(hle_gxm_ctx, SCE_GXM_STENCIL_FUNC_EQUAL, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_ZERO, 0xFF, 0xFF);
        sceGxmSetVertexProgram(hle_gxm_ctx, sea.vs);
        sceGxmSetFragmentProgram(hle_gxm_ctx, sea.surf_fs);
        const int ready = sceGxmReserveVertexDefaultUniformBuffer(hle_gxm_ctx, &to_gpu) >= 0;
        if (ready) {
            for (int k = 0; k < SEA_NAMES; k++) sceGxmSetUniformDataF(to_gpu, sea.u[k], 0, k == SEA_WAVE ? 128 : 4, k == SEA_WAVE ? wave[0] : u[k]);
            sceGxmSetFragmentTexture(hle_gxm_ctx, sea.surf_foam, (const SceGxmTexture *)t->tex->gpu);
            sceGxmSetVertexStream(hle_gxm_ctx, 0, t->mesh->v);
            sceGxmDraw(hle_gxm_ctx, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, t->mesh->i, t->mesh->in);
        }
        sceGxmSetFrontStencilFunc(hle_gxm_ctx, SCE_GXM_STENCIL_FUNC_ALWAYS, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, 0xFF, 0xFF);
        n_calls += 2;
        if (!ready) return 0;
    }
    if (!(least > 0) || !sea.shade) return 1;
    const float par[4] = {least, least, least, least};
    sceGxmSetFragmentProgram(hle_gxm_ctx, sea.shade);                 /* the same points: the vertices' numbers are still in force */
    if (sceGxmReserveFragmentDefaultUniformBuffer(hle_gxm_ctx, &to_gpu) < 0) return 1;
    sceGxmSetUniformDataF(to_gpu, sea.par, 0, 4, par);
    n_calls++;
    return sceGxmDraw(hle_gxm_ctx, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, t->mesh->i, t->mesh->in) >= 0;
}

static float seen_part(const ScarTexture *t)
{
    for (int k = 0; k < SCAR_FLARES; k++) if (seen[k].tex == t) return seen[k].part;
    return 0;
}
static void seen_read(unsigned f)                                     /* what was counted FRAMES frames ago, and room for this one's */
{
    volatile uint32_t *c = (volatile uint32_t *)(seen_mem + f * CORES * SEEN_STEP);
    for (int k = 0; k < SCAR_FLARES; k++) {
        uint32_t n[2] = {0, 0};
        for (int g = 0; g < CORES; g++) for (int j = 0; j < 2; j++) n[j] += c[g * SEEN_STEP / 4 + 2 * k + j];
        seen[k].tex = seen_tex[f][k];
        seen[k].part = n[0] ? n[1] >= n[0] ? 1 : (float)n[1] / n[0] : 0;
        if (seen_tex[f][k]) { n_squares++; n_seen += n[0] > 0; }
        seen_tex[f][k] = NULL;
    }
    for (int g = 0; g < CORES * SEEN_STEP / 4; g++) c[g] = 0;
    sceGxmSetVisibilityBuffer(hle_gxm_ctx, (void *)c, SEEN_STEP);
}

/* what the stencil does: nothing; count the faces of volumes, by the depth alone: no fragment is worked out for them; the sheet: only where something was
   counted. The count stays: see "bare" below */
static int unpainted;                  /* a pass that only measures: no fragment is worked out for anything */
static void stencil(int shadow)
{
    const SceGxmFragmentProgramMode paint = shadow == 1 || unpainted ? SCE_GXM_FRAGMENT_PROGRAM_DISABLED : SCE_GXM_FRAGMENT_PROGRAM_ENABLED;
    sceGxmSetFrontFragmentProgramEnable(hle_gxm_ctx, paint);
    sceGxmSetBackFragmentProgramEnable(hle_gxm_ctx, paint);
    sceGxmSetTwoSidedEnable(hle_gxm_ctx, shadow == 1 ? SCE_GXM_TWO_SIDED_ENABLED : SCE_GXM_TWO_SIDED_DISABLED);
    if (shadow == 1) {                                                /* the faces behind the scenery are counted, not those before it (scar_draw.c) */
        sceGxmSetFrontStencilFunc(hle_gxm_ctx, SCE_GXM_STENCIL_FUNC_ALWAYS, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_INCR_WRAP, SCE_GXM_STENCIL_OP_KEEP, 0xFF, 0xFF);
        sceGxmSetBackStencilFunc(hle_gxm_ctx, SCE_GXM_STENCIL_FUNC_ALWAYS, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_DECR_WRAP, SCE_GXM_STENCIL_OP_KEEP, 0xFF, 0xFF);
        depth_state(SCE_GXM_DEPTH_FUNC_LESS_EQUAL, 0);
        sceGxmSetBackDepthFunc(hle_gxm_ctx, SCE_GXM_DEPTH_FUNC_LESS_EQUAL);
        sceGxmSetBackDepthWriteEnable(hle_gxm_ctx, SCE_GXM_DEPTH_WRITE_DISABLED);
    } else if (shadow == 2) {
        sceGxmSetFrontStencilFunc(hle_gxm_ctx, SCE_GXM_STENCIL_FUNC_NOT_EQUAL, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, 0xFF, 0xFF);
        sceGxmSetFrontStencilRef(hle_gxm_ctx, 0);
    } else
        sceGxmSetFrontStencilFunc(hle_gxm_ctx, SCE_GXM_STENCIL_FUNC_ALWAYS, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, 0xFF, 0xFF);
}

/* sheets that change nothing but the depth or the stencil (colour x 0 + what is there x 1): the GPU works out no fragment for them, and what lies under them and is
   covered later is not painted for their sake */
int scar_be_cuts = 7;                  /* --gpu-cuts: a sum: 1 sheets without fragments, 2 meshes beyond the edges not sent, 4 points given twice joined (scar_draw.c). 0: none */
static void colour(int on)
{
    if (!(scar_be_cuts & 1)) on = 1;
    const SceGxmFragmentProgramMode paint = on && !unpainted ? SCE_GXM_FRAGMENT_PROGRAM_ENABLED : SCE_GXM_FRAGMENT_PROGRAM_DISABLED;
    sceGxmSetFrontFragmentProgramEnable(hle_gxm_ctx, paint);
    sceGxmSetBackFragmentProgramEnable(hle_gxm_ctx, paint);
}
static int begin(SceGxmRenderTarget *to)
{
    const int e = sceGxmBeginScene(hle_gxm_ctx, 0, to, NULL, NULL, NULL, &surf[cur], &depth);
    if (e < 0) { if (n_failed++ < 8) LOG("DRAW: sceGxmBeginScene: %08x\n", (unsigned)e); return 0; }
    sceGxmSetDefaultRegionClipAndViewport(hle_gxm_ctx, W, H);
    sceGxmSetViewport(hle_gxm_ctx, W / 2, W / 2, H / 2, -H / 2, 0, 1);
    sceGxmSetCullMode(hle_gxm_ctx, SCE_GXM_CULL_NONE);
    stencil(0);
    return 1;
}
/* ends the scene and begins another on the third picture, made from the one before; the rest of the list goes on top. 0: there is no scene any more */
static int draw_rage(const ScarRage *r)
{
    const int from = cur, onto = spare;
    stencil(0);
    sceGxmEndScene(hle_gxm_ctx, NULL, NULL);
    cur = onto;
    if (!begin(rage.target)) { cur = from; return 0; }
    spare = from;
    SceGxmTexture g = picture[from];
    sceGxmTextureSetMinFilter(&g, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&g, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetUAddrMode(&g, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(&g, SCE_GXM_TEXTURE_ADDR_CLAMP);
    const float tone[4] = {r->tone[0], r->tone[1], r->tone[2], r->glow}, slope[4] = {r->slope[0], r->slope[1], r->slope[2], r->dark}, fall[4] = {r->fall, SCAR_RAGE_SHARP, 0, 0};
    void *to;
    depth_state(SCE_GXM_DEPTH_FUNC_ALWAYS, 0);
    sceGxmSetVertexProgram(hle_gxm_ctx, rage.vs);
    sceGxmSetFragmentProgram(hle_gxm_ctx, rage.fs);
    if (sceGxmReserveFragmentDefaultUniformBuffer(hle_gxm_ctx, &to) >= 0) {
        sceGxmSetUniformDataF(to, rage.tone, 0, 4, tone);
        sceGxmSetUniformDataF(to, rage.slope, 0, 4, slope);
        sceGxmSetUniformDataF(to, rage.fall, 0, 4, fall);
        sceGxmSetFragmentTexture(hle_gxm_ctx, rage.tex, &g);
        sceGxmSetVertexStream(hle_gxm_ctx, 0, sheet);
        if (sceGxmDraw(hle_gxm_ctx, SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, SCE_GXM_INDEX_FORMAT_U16, sheet_i, 4) < 0) n_failed++; else n_calls++;
    }
    return 1;
}

/* the list into the scene begun, up to its end; 0: there is no scene any more. again: only to measure, the sun's squares are not counted twice */
const ScarItem *scar_be_behind;
uint32_t scar_be_front = ~0u;
static const ScarItem *list_behind;                                          /* of the list being drawn */
static uint32_t list_front = ~0u;
static inline const ScarItem *nth(const ScarItem *it, uint32_t q) { return q < list_front ? it + q : list_behind + (q - list_front); }
static int paint_list(const ScarItem *it, uint32_t n, const float (*light)[8][4], const float (*bones)[SCAR_BONES * 3][4], unsigned slot, int again)
{
    {                                                                  /* the last picture is under this one: a black sheet first. Its alpha is 0, as on the PS2: the
                                                                          sky and the trees' crowns before it leave the alpha alone, and where a shadow's volume is
                                                                          open towards the sky the shadows' sheet takes that share of the light (it was 1: a black sky) */
        static const float m[4][4] = {{2, 0, 0, 0}, {0, 2, 0, 0}, {0, 0, 0, 0}, {-1, -1, 0.5f, 1}}, s[4] = {1, 1, 0, 0}, whole[4] = {1, 1, 0, 0}, p[4] = {0, 0.5f, 0, 0};      /* (its own alpha comes out as 1, or a hair under: "full" from half on, and so 0) */
        depth_state(SCE_GXM_DEPTH_FUNC_ALWAYS, 0);
        sceGxmSetVertexProgram(hle_gxm_ctx, vprog[0]);
        sceGxmSetFragmentProgram(hle_gxm_ctx, fprog[0][0][0][0]);
        one(0, 0, 0, m, s, whole, whole, p, NULL, NULL, NULL, &white, sheet, SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, sheet_i, 4);
    }
    int lit = 0, look = 0, depth_now = -1, shadow = 0, laid = 0, bare = 0;
    int16_t inside[4] = {0, 639, 0, 447};                             /* the scissor in force; masks: how many the stencil has had */
    uint8_t masks = 0;
    uint32_t dark = 0;                                                /* the draws before this one have shadows of people laid over them */
    int going = 1;
    for (uint32_t q = 0; q < n; q++) if (nth(it, q)->shadow == 2 && !nth(it, q)->blend) dark = q;      /* (a room's sheet does not look at the alpha) */
    const float least = dark ? nth(it, dark)->fix : 0;
    uint32_t sea_at = 0;
    int foamy = 0;
    if (sea.on && sea.surf_fs) for (uint32_t q = 0; q < n && !sea_at; q++) if (nth(it, q)->sea && !nth(it, q)->tex->bad) sea_at = q;
    for (uint32_t q = 0; q < n; q++) {
        const ScarItem *t = nth(it, q);
        const ScarMesh *m = t->mesh;
        if (t->rage) {                                                 /* a new scene has nothing in its depth and stencil, and none of the state above */
            if (!rage.on) continue;
            if (!(going = draw_rage(t->rage))) break;
            lit = look = depth_now = -1;
            shadow = laid = bare = masks = 0;
            inside[0] = inside[2] = 0; inside[1] = 639; inside[3] = 447;
            continue;
        }
        if (is_surf(t)) {                                              /* with the sea, if any of them can be seen */
            float o[4][4];
            if (q < sea_at && !foamy) {
                placed(t, o);
                for (int i = 0; i < 4; i++) o[i][0] *= 0.75f;
                foamy = !outside(t, (const float(*)[4])o);
            }
            continue;
        }
        if (t->shadow != shadow) {
            shadow = t->shadow;
            if (shadow == 1 && (masks || laid)) {                      /* the marks of scissors, or the last shadows, would count as faces */
                static const float all[4][4] = {{2, 0, 0, 0}, {0, 2, 0, 0}, {0, 0, 0, 0}, {-1, -1, 0.5f, 1}}, s[4] = {1, 1, 0, 0}, none[4] = {0, 0, 0, 0}, p[4] = {0, 1, 1, 0};
                sceGxmSetFrontStencilFunc(hle_gxm_ctx, SCE_GXM_STENCIL_FUNC_ALWAYS, SCE_GXM_STENCIL_OP_ZERO, SCE_GXM_STENCIL_OP_ZERO, SCE_GXM_STENCIL_OP_ZERO, 0xFF, 0xFF);
                depth_state(SCE_GXM_DEPTH_FUNC_ALWAYS, 0);
                sceGxmSetVertexProgram(hle_gxm_ctx, vprog[PLAIN]);
                sceGxmSetFragmentProgram(hle_gxm_ctx, fprog[PLAIN][1][0][1]);
                colour(0);                                             /* (stencil() below turns it on again, or not) */
                one(PLAIN, 1, 0, all, s, none, none, p, NULL, NULL, NULL, &white, sheet, SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, sheet_i, 4);
                lit = look = -1;
            }
            stencil(shadow);
            depth_now = -1;
            if (shadow == 2) { laid = !t->blend; if (masks < 64) masks = 64; }      /* (more than there are shadows over one another; a room's sheet leaves the alpha alone) */
            inside[1] = -1;                                            /* the scissor's own use of the stencil is over */
        }
        /* where a shadow lies the PS2 leaves out (DATE) the shadows of trees and the shine: no light 0 is left there to take or to throw back. The sheet made
           the alpha 0 there, and what makes it anew after the scenery goes around too */
        const int now_bare = laid && !shadow && (t->blend == 6 || (t->mask == 2 && t->on_top && !t->scissored));
        if (now_bare != bare) {
            bare = now_bare;
            stencil(0);
            inside[1] = -1;
            if (bare) {
                sceGxmSetFrontStencilFunc(hle_gxm_ctx, SCE_GXM_STENCIL_FUNC_EQUAL, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, 0xFF, 0xFF);
                sceGxmSetFrontStencilRef(hle_gxm_ctx, 0);
            }
        }
        /* (volumes and their sheet cover the whole picture and have the stencil for themselves: the scissor's KEEP here made it count one side of them alone) */
        if (!shadow && !bare && memcmp(inside, t->scissor, sizeof inside)) {
            memcpy(inside, t->scissor, sizeof inside);
            if (t->scissored && masks < 255) {                         /* the GPU's own clips whole tiles of 32: the exact edges are marked in the stencil */
                const float x0 = (inside[0] / 320.0f - 1) * 0.75f, x1 = ((inside[1] + 1) / 320.0f - 1) * 0.75f, y0 = 1 - inside[2] / 224.0f, y1 = 1 - (inside[3] + 1) / 224.0f;
                const float mark[4][4] = {{x1 - x0, 0, 0, 0}, {0, y1 - y0, 0, 0}, {0, 0, 0, 0}, {x0, y0, 0.5f, 1}};
                static const float s[4] = {1, 1, 0, 0}, none[4] = {0, 0, 0, 0}, p[4] = {0, 1, 0, 0};
                masks++;
                sceGxmSetFrontStencilFunc(hle_gxm_ctx, SCE_GXM_STENCIL_FUNC_ALWAYS, SCE_GXM_STENCIL_OP_REPLACE, SCE_GXM_STENCIL_OP_REPLACE, SCE_GXM_STENCIL_OP_REPLACE, 0xFF, 0xFF);
                sceGxmSetFrontStencilRef(hle_gxm_ctx, masks);
                depth_state(SCE_GXM_DEPTH_FUNC_ALWAYS, 0);
                sceGxmSetVertexProgram(hle_gxm_ctx, vprog[PLAIN]);
                sceGxmSetFragmentProgram(hle_gxm_ctx, fprog[PLAIN][1][0][1]);
                colour(0);
                one(PLAIN, 1, 0, mark, s, none, none, p, NULL, NULL, NULL, &white, sheet, SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, sheet_i, 4);
                colour(1);
                sceGxmSetFrontStencilFunc(hle_gxm_ctx, SCE_GXM_STENCIL_FUNC_EQUAL, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, 0xFF, 0xFF);
                lit = look = depth_now = -1;
            } else sceGxmSetFrontStencilFunc(hle_gxm_ctx, SCE_GXM_STENCIL_FUNC_ALWAYS, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, 0xFF, 0xFF);
        }
        const int whole = m->lit && !t->shine && !t->blend, over = q < dark && t->blend == 1 && !t->mask, blend = t->shadow == 2 && !t->blend ? DARKER : whole ? LIT_WHOLE : over ? t->full ? WHOLE_OVER : OVER : t->blend;
        const int mask = t->mask == 2 && t->blend > 1 ? 0 : t->mask, k = blend << 3 | t->cut << 2 | mask, 
                  form = t->shine ? (m->mixed ? MIXED_SHINE : SHINE) : m->skinned ? (t->wounds[0] | t->wounds[1] ? WOUNDED : SKINNED) : m->mixed ? MIXED : m->lit;
        if (t->sea) {
            if (!sea.on || t->tex->bad) continue;
            depth_state(SCE_GXM_DEPTH_FUNC_LESS_EQUAL, 1);
            if (draw_sea(t, q < dark ? least : 0, it, q, foamy)) { n_calls++; n_tris += m->in / 3; } else n_failed++;
            lit = look = depth_now = -1;
            continue;
        }
        if (!vprog[form]) continue;
        if (form != lit || k != look) {
            if (form != lit) sceGxmSetVertexProgram(hle_gxm_ctx, vprog[form]);
            sceGxmSetFragmentProgram(hle_gxm_ctx, fprog[form][blend][t->cut][mask]);
            lit = form;
            look = k;
        }
        const int d = t->on_top << 2 | t->no_depth_write;
        if (d != depth_now && shadow != 1) { depth_state(t->on_top ? SCE_GXM_DEPTH_FUNC_ALWAYS : t->no_depth_write == 2 ? SCE_GXM_DEPTH_FUNC_LESS : SCE_GXM_DEPTH_FUNC_LESS_EQUAL, !t->no_depth_write); depth_now = d; }
        float o[4][4];
        placed(t, o);
        for (int i = 0; i < 4; i++) o[i][0] *= 0.75f;
        if ((scar_be_cuts & 2) && outside(t, (const float(*)[4])o)) { n_outside++; verts_outside += m->vn; continue; }
        const float tint[4] = {t->tint[0], t->tint[1], t->tint[2], whole ? 0 : 1};
        const float scale[4] = {m->scale, m->uv_scale, m->normal_scale, t->mix}, fix = t->flare == 3 ? t->fix * seen_part(t->tex) : t->blend ? t->fix : t->full ? -1 : 0.998f, par[4] = {t->limit, fix, q < dark ? least : 1, q < dark ? least : 0};
        if (t->flare == 3 && fix <= 0) continue;
        const int counted = !again && (t->flare == 1 || t->flare == 2);
        if (counted) {
            seen_tex[slot][t->flare_k] = t->tex;
            sceGxmSetFrontVisibilityTestIndex(hle_gxm_ctx, 2 * t->flare_k + t->flare - 1);
            sceGxmSetFrontVisibilityTestOp(hle_gxm_ctx, SCE_GXM_VISIBILITY_TEST_OP_INCREMENT);
            sceGxmSetFrontVisibilityTestEnable(hle_gxm_ctx, SCE_GXM_VISIBILITY_TEST_ENABLED);
        }
        if (t->blank) colour(0);
        if (m->skinned) bone_n = (0x400 - m->bone_base) / 4;
        const SceGxmTexture *tx = t->tex ? (const SceGxmTexture *)t->tex->gpu : &white;
        SceGxmTexture held;                                            /* (the context keeps the words, not where they are) */
        if (t->clamp && t->tex && t->tex->px) {
            held = *tx;
            if (t->clamp & 1) sceGxmTextureSetUAddrMode(&held, SCE_GXM_TEXTURE_ADDR_CLAMP);
            if (t->clamp & 2) sceGxmTextureSetVAddrMode(&held, SCE_GXM_TEXTURE_ADDR_CLAMP);
            tx = &held;
        }
        if (one(lit, blend, t->cut, (const float(*)[4])o, scale, t->fade, tint, par, lit ? light[t->light] : NULL,
                m->skinned ? bones[t->bones] : NULL, t->wounds, tx, lit >= SKINNED ? (const void *)m->sv : (const void *)m->v, SCE_GXM_PRIMITIVE_TRIANGLES, m->i, m->in)) {
            n_calls++;
            n_tris += m->in / 3;
            verts_now += m->vn;
        } else n_failed++;
        if (t->blank) colour(1);
        if (counted) sceGxmSetFrontVisibilityTestEnable(hle_gxm_ctx, SCE_GXM_VISIBILITY_TEST_DISABLED);
    }
    if (going && (shadow || bare || unpainted)) { unpainted = 0; stencil(0); }
    return going;
}
/* --gpu-parts 1: what the GPU's time of a timed frame is made of. The same list three times more, one after the other, into the picture that is made next (nobody shows
   it): cut to one tile, so that hardly more than the vertices is left; whole, but only its depth and stencil; whole. The last less the second: shaders and textures.
   The frame before them takes that much longer: only to measure */
int scar_be_parts;
static void parts(const ScarItem *it, uint32_t n, const float (*light)[8][4], const float (*bones)[SCAR_BONES * 3][4], unsigned slot)
{
    static uint64_t us[5], times;
    const int cuts = scar_be_cuts, small = halved;
    for (uint32_t q = 0; q < n; q++) if (nth(it, q)->rage) return;           /* (it changes pictures halfway) */
    const uint64_t beyond = n_outside, beyond_v = verts_outside, calls = n_calls, tris = n_tris, failed = n_failed;
    const uint32_t verts = verts_now, no[3] = {refused[0], refused[1], refused[2]};
    int k = 0;
    for (; k < 5; k++) {
        if (!begin(target)) break;
        scar_be_cuts = k == 3 ? 0 : cuts;                              /* the fourth without the first two cuts, the fifth with numbers of 32 bits */
        halved = k == 4 ? 0 : small;
        if (k == 0) sceGxmSetRegionClip(hle_gxm_ctx, SCE_GXM_REGION_CLIP_OUTSIDE, 0, 0, 31, 31);
        unpainted = k == 1;
        if (unpainted) stencil(0);
        paint_list(it, n, light, bones, slot, 1);
        sceGxmEndScene(hle_gxm_ctx, NULL, NULL);
        const SceInt64 t0 = sceKernelGetProcessTimeWide();         /* as the frame's own time is taken */
        sceGxmFinish(hle_gxm_ctx);
        us[k] += sceKernelGetProcessTimeWide() - t0;
    }
    n_outside = beyond; verts_outside = beyond_v; scar_be_cuts = cuts; halved = small;
    n_calls = calls; n_tris = tris; n_failed = failed; verts_now = verts;
    memcpy(refused, no, sizeof refused);
    if (k == 5 && ++times % 4 == 0) {
        LOG("DRAW parts (4 frames), GPU: one tile %.2f ms, depth alone %.2f ms, all %.2f ms, without the cuts %.2f ms, in 32 bits %.2f ms; the last: %u draws, %u vertices\n",
            us[0] / 4000.0, us[1] / 4000.0, us[2] / 4000.0, us[3] / 4000.0, us[4] / 4000.0, (unsigned)n, (unsigned)verts);
        memset(us, 0, sizeof us);
    }
}

/* how long the GPU works on a picture, without anybody waiting for it: one in 16 is watched, from when it could begin (it was given, and the one before was done) */
static SceUID watch = -1;
static uint32_t watched;                                              /* the picture before the one to watch, as done_at tells it */
static SceInt64 given_at[4], us_watched, us_watched_most;
static uint32_t n_watched;
static int watcher(SceSize an, void *a)
{
    (void)an; (void)a;
    for (;;) {
        if (sceKernelWaitSema(watch, 1, NULL) < 0) return 0;
        const uint32_t v = watched;
        const SceInt64 from = sceKernelGetProcessTimeWide();
        SceInt64 t[2] = {0, 0};
        int ok = 1;
        for (int k = 0; k < 2 && ok; k++) {
            while ((int32_t)(*done_at - (v + k)) < 0 && ok) { sceKernelDelayThread(500); ok = sceKernelGetProcessTimeWide() - from < 300000; }
            t[k] = sceKernelGetProcessTimeWide();
        }
        if (!ok) continue;
        const SceInt64 g = __atomic_load_n(&given_at[(v + 1) & 3], __ATOMIC_ACQUIRE), us = t[1] - (g > t[0] ? g : t[0]);
        us_watched += us; n_watched++;
        if (us > us_watched_most) us_watched_most = us;
    }
}
static void watch_it(uint32_t no)                                     /* `no` was just given */
{
    static int tried;
    if (!scar_beside || !done_at) return;
    __atomic_store_n(&given_at[no & 3], sceKernelGetProcessTimeWide(), __ATOMIC_RELEASE);
    if (no % 16) return;
    if (!tried) {
        tried = 1;
        watch = sceKernelCreateSema("scar_draw_watch", 0, 0, 1, NULL);
        const SceUID th = watch < 0 ? -1 : sceKernelCreateThread("scar_draw_watch", watcher, 0x100000E0, 0x4000, 0,
                                                                  SCE_KERNEL_CPU_MASK_USER_0 | SCE_KERNEL_CPU_MASK_USER_1 | SCE_KERNEL_CPU_MASK_USER_2, NULL);
        if (th < 0 || sceKernelStartThread(th, 0, NULL) < 0) watch = -1;
    }
    watched = no;
    if (watch >= 0) sceKernelSignalSema(watch, 1);
}

static void draw_list(const ScarItem *it, uint32_t n, const ScarItem *sky, uint32_t sky_n, const float (*light)[8][4], const float (*bones)[SCAR_BONES * 3][4])
{
    const int timed = n && (scar_beside && !scar_be_parts ? n_frames % 4096 == 4095 : n_frames % 256 == 255);      /* (it waits for the GPU: a picture later on the screen) */
    if (timed) sceGxmFinish(hle_gxm_ctx);
    const SceInt64 t0 = sceKernelGetProcessTimeWide();
    const unsigned slot = n_frames % FRAMES;
    if (sea.on && sky_n && (!sea.made || n_frames + 1 - sea.made >= SKY_EVERY))
        for (uint32_t q = 0; q < n; q++) if (nth(it, q)->sea) { draw_sky(sky, sky_n, light); break; }
    seen_read(slot);
    /* a frame's own memory is used again FRAMES frames later: normally the GPU is long done with it */
    if (done_at && n_frames) {
        const uint32_t behind = (uint32_t)n_frames - *done_at;
        if (behind > behind_most) behind_most = behind;
        if (behind >= FRAMES - 1) { sceGxmFinish(hle_gxm_ctx); n_held++; }
    }
    verts_now = 0;
    if (!begin(target)) goto done;
    if (paint_list(it, n, light, bones, slot, 0)) {
        const SceGxmNotification painted = {done_at, (uint32_t)n_frames + 1};
        sceGxmEndScene(hle_gxm_ctx, NULL, done_at ? &painted : NULL);
        watch_it((uint32_t)n_frames + 1);
    }
    if (verts_now > verts_most) verts_most = verts_now;
    if (n > draws_most) draws_most = n;
    shown = cur;
    cur = last;
    last = shown;
    const SceInt64 t1 = sceKernelGetProcessTimeWide();
    if (timed) {
        sceGxmFinish(hle_gxm_ctx);
        us_cpu += t1 - t0;
        us_gpu += sceKernelGetProcessTimeWide() - t1;
        if (++n_timed % 4 == 0)
            LOG("DRAW time (4 frames, one in 256): CPU %.2f ms, GPU %.2f ms; the last: %u draws\n", us_cpu / 4000.0, us_gpu / 4000.0, (unsigned)n),
            us_cpu = us_gpu = 0;
        if (scar_be_parts) parts(it, n, light, bones, slot);
    }
done:
    late_some();
    n_frames++;
}

/* ------------------------------------------------------------------ on another core
   The GXM context has one user at a time: whoever wants it next (PS2RC's present, a finish, this file) comes through hle_gxm_close_scene or
   scar_be_wait, on the game's thread, and waits there for the list to be done. */
int scar_be_thread = 1;
static struct { const ScarItem *it, *sky; uint32_t n, sky_n; const float (*light)[8][4]; const float (*bones)[SCAR_BONES * 3][4]; } job;
static SceUID go = -1, finished = -1;
static int busy;
static uint64_t n_waits, us_waits;
/* --beside: the thread of the lists also puts the pictures on the screen, when scar_show.h says. PS2RC does that on the game's thread, which then waited for a list to
   end. The job says which: a list, or only the screen. The GPU's context is the thread's from the moment it is told until it says it finished, as with a list */
static ScarShow show;
static void (*on_screen)(void);                                        /* PS2RC's own */
static SceUID drawer_id = -1;
/* --beside-lists 3: a list is drawn when a core has nothing better to do, but the screen does not wait for that */
#define DRAWER_FIRST (0x10000100 - 16)
#define DRAWER_LAST 0x10000116                                        /* under the hands of the picture (0x10000114) */
static int drawer_last;
static void drawer_goes(int first) { if (drawer_last) sceKernelChangeThreadPriority(drawer_id, first ? DRAWER_FIRST : DRAWER_LAST); }
static void put(void)
{
    if (on_screen) on_screen();
    scar_show_done(&show);
    hle_gxm_scene_owner(scar_be_wait);                                 /* (it took it away) */
}

static int drawer(SceSize an, void *a)
{
    (void)an; (void)a;
    for (;;) {
        if (sceKernelWaitSema(go, 1, NULL) < 0) return 0;
        if (job.it) {
            draw_list(job.it, job.n, job.sky, job.sky_n, job.light, job.bones);
            if (on_screen && scar_show_made(&show)) { drawer_goes(1); put(); drawer_goes(0); }
        } else { put(); drawer_goes(0); }
        sceKernelSignalSema(finished, 1);
    }
}

void scar_be_wait(void)
{
    if (!busy || sceKernelGetThreadId() == drawer_id) return;
    scar_beside_gpu(1);                                                /* --beside: the picture's thread and the one that shows it may both be here */
    if (!busy) { scar_beside_gpu(0); return; }
    if (sceKernelPollSema(finished, 1) < 0) {
        const SceInt64 t = sceKernelGetProcessTimeWide();
        sceKernelWaitSema(finished, 1, NULL);
        us_waits += sceKernelGetProcessTimeWide() - t;
        n_waits++;
    }
    busy = 0;
    scar_beside_gpu(0);
}

#ifdef SCAR_BESIDE
void scar_beside_worker(int k, int id);                            /* scar_beside.c: whose times the log tells */
static int lists_core(void)
{
    if (scar_core4()) return SCE_KERNEL_CPU_MASK_SYSTEM;           /* open to the game: a list goes to the GPU as soon as it is made, and no hand waits */
    if (scar_beside && scar_beside_lists == 3) return SCE_KERNEL_CPU_MASK_USER_0 | SCE_KERNEL_CPU_MASK_USER_1 | SCE_KERNEL_CPU_MASK_USER_2;
    return scar_beside && scar_beside_lists == 1 ? SCE_KERNEL_CPU_MASK_USER_1 : SCE_KERNEL_CPU_MASK_USER_2;
}
static int lists_free(void) { return scar_beside && scar_beside_lists == 3 && !scar_core4(); }
#else
static int lists_core(void) { return scar_core4_or(SCE_KERNEL_CPU_MASK_USER_2); }
static int lists_free(void) { return 0; }
#endif
static int thread_up(void)
{
    static int tried;
    if (!tried) {
        tried = 1;
        go = sceKernelCreateSema("scar_draw_go", 0, 0, 1, NULL);
        finished = sceKernelCreateSema("scar_draw_done", 0, 0, 1, NULL);
        const SceUID th = go < 0 || finished < 0 ? -1 : sceKernelCreateThread("scar_draw", drawer, lists_free() ? DRAWER_LAST : DRAWER_FIRST, 0x10000, 0, lists_core(), NULL);
        const int e = th < 0 ? th : sceKernelStartThread(th, 0, NULL);
        if (e < 0) { LOG("DRAW: no thread of its own (%08x): the game's draws\n", (unsigned)e); scar_be_thread = 0; }
        else {
            drawer_id = th;
            drawer_last = lists_free();
#ifdef SCAR_BESIDE
            scar_beside_worker(4, th);
#endif
            if (lists_free()) LOG("DRAW: the lists are drawn on whichever core has nothing to do\n");
            else LOG("DRAW: the lists are drawn on core %d\n", scar_core4() ? 3 : lists_core() == SCE_KERNEL_CPU_MASK_USER_1 ? 1 : 2);
        }
    }
    return scar_be_thread;
}

void scar_be_frame(const ScarItem *it, uint32_t n, const ScarItem *sky, uint32_t sky_n, const float (*light)[8][4], const float (*bones)[SCAR_BONES * 3][4])
{
    scar_beside_gpu(1);
    if (!up()) { scar_beside_gpu(0); return; }
    scar_be_wait();
    hle_gxm_close_scene();
    list_behind = scar_be_behind; list_front = scar_be_front;
    if (scar_be_thread && thread_up()) {
        job.it = it; job.n = n; job.sky = sky; job.sky_n = sky_n; job.light = light; job.bones = bones;
        busy = 1;
        hle_gxm_scene_owner(scar_be_wait);
        sceKernelSignalSema(go, 1);
    } else draw_list(it, n, sky, sky_n, light, bones);
    scar_beside_gpu(0);
    pool_frame++;
    scar_pool_frame(&pool[0], pool_frame);
    scar_pool_frame(&pool[1], pool_frame);
    frame_k = (frame_k + 1) % FRAMES;
    frame_at = 0;
}

/* PS2RC, every second blank, on the game's thread. 1: it goes to the screen from here */
int hle_pack_present_async(void (*f)(void))
{
    if (!scar_beside) return 0;
    if (scar_be_thread && scar_draw_on && drawer_id >= 0) { on_screen = f; return 1; }
    scar_beside_gpu(1);
    f();
    scar_beside_gpu(0);
    return 1;
}
/* every blank, on the game's thread: it never waits here */
void scar_be_blank(void)
{
    if (!on_screen) return;
    if (!scar_beside_gpu_free()) { show.blank++; return; }             /* a list is about to go: the picture after it */
    if (busy && sceKernelPollSema(finished, 1) >= 0) busy = 0;
    if (busy) show.blank++;                                            /* and here one is going */
    else if (scar_show_blank(&show)) {
        job.it = NULL;
        busy = 1;
        hle_gxm_scene_owner(scar_be_wait);
        drawer_goes(1);
        sceKernelSignalSema(go, 1);
    }
    scar_beside_gpu(0);
}

int hle_pack_display_tex(uintptr_t *t, float uv[4])                    /* PS2RC asks for the picture to put on the screen */
{
    if (scar_movie_tex(t, uv)) return 1;
    if (!scar_draw_on) return 0;
    scar_be_wait();
    if (shown < 0) return 0;
    *t = (uintptr_t)&picture[shown];
    uv[0] = uv[1] = 0;
    uv[2] = uv[3] = 1;
    return 1;
}

void scar_be_faults(void)
{
    if (state <= 0) return;
    scar_be_wait();
    LOG("DRAW now, beyond the edges: %llu draws, %llu vertices a frame left out\n", (unsigned long long)(n_outside / (n_frames ? n_frames : 1)), (unsigned long long)(verts_outside / (n_frames ? n_frames : 1)));
    LOG("DRAW now, GPU: refused %u uniforms of vertices (%08x), %u of points (%08x), %u draws (%08x), %llu failures in all; the largest frame %u draws, %u vertices; %u frames behind at most, waited for %u times\n",
        (unsigned)refused[0], (unsigned)refused_as[0], (unsigned)refused[1], (unsigned)refused_as[1], (unsigned)refused[2], (unsigned)refused_as[2], (unsigned long long)n_failed,
        (unsigned)draws_most, (unsigned)verts_most, (unsigned)behind_most, (unsigned)n_held);
    draws_most = verts_most = 0;
    if (n_watched) {
        LOG("DRAW now, GPU: %.2f ms for a picture, %.2f the most (%u watched)\n", us_watched / 1000.0 / n_watched, us_watched_most / 1000.0, (unsigned)n_watched);
        us_watched = us_watched_most = 0; n_watched = 0;
    }
    if (on_screen) {
        static ScarShow old; static SceInt64 at;
        const SceInt64 t = sceKernelGetProcessTimeWide();
        if (at) LOG("SCREEN: %.1f new pictures a second; %u came a blank or more late, %u were never seen\n", (show.shown - old.shown) * 1e6 / (double)(t - at), (unsigned)(show.late - old.late), (unsigned)(show.lost - old.lost));
        old = show; at = t;
    }
}

void scar_be_picture(const char *path)
{
    scar_be_wait();
    if (state <= 0 || shown < 0) return;
    scar_beside_gpu(1);
    hle_gxm_finish();
    scar_beside_gpu(0);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    static uint8_t row[W * 3];
    uint8_t h[54] = {'B', 'M'};
    const uint32_t v[13] = {54 + W * H * 3, 0, 54, 40, W, H, 1 | 24 << 16, 0, W * H * 3, 0, 0, 0, 0};
    memcpy(h + 2, v, sizeof v);
    fwrite(h, 1, sizeof h, f);
    for (int y = H - 1; y >= 0; y--) {
        static uint32_t line[W];
        memcpy(line, picture_mem[shown] + y * W, sizeof line);
        for (int x = 0; x < W; x++) for (int j = 0; j < 3; j++) row[3 * x + j] = (uint8_t)(line[x] >> 8 * (2 - j));
        fwrite(row, 1, sizeof row, f);
    }
    fclose(f);
    LOG("DRAW: the GPU's own picture: %s\n", path);
}

void scar_be_report(void)
{
    scar_be_wait();
    LOG("DRAW: the game waited for the other core %llu times, %.1f ms in all\n", (unsigned long long)n_waits, us_waits / 1000.0);
    const unsigned long long f = n_frames ? n_frames : 1;
    LOG("DRAW: the sun's squares were counted in %llu of %llu\n", (unsigned long long)n_seen, (unsigned long long)n_squares);
    LOG("DRAW GPU: %s; %llu frames, %llu draws and %llu triangles a frame, %llu failures; most memory: textures %u KB, meshes %u KB, one frame's %u KB\n",
        state > 0 ? "used" : "NOT USED", (unsigned long long)n_frames, (unsigned long long)n_calls / f, (unsigned long long)n_tris / f,
        (unsigned long long)n_failed, state > 0 ? (unsigned)((pool[1].cap - pool[1].low) >> 10) : 0, state > 0 ? (unsigned)((pool[0].cap - pool[0].low) >> 10) : 0, (unsigned)(frame_top >> 10));
}
#else
typedef int scar_draw_gxm_is_for_the_vita;
#endif
