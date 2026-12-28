/* room.c - draws one recorded room of the game with the Vita's GPU (sceGxm) and measures it. No game code runs here.
 *
 * app0:room.bin comes from tools/make_room.py. The shaders are compiled on the Vita by vitaShaRK, which needs the system's own
 * compiler, ur0:data/libshacccg.suprx. Results: ux0:data/scarface-sala/resultado.txt, and tela.bmp, the first picture.
 *
 * The measure draws each test's frames one at a time: "CPU" is the time to write the commands, "GPU" from the end of the
 * scene to sceGxmFinish. After it the camera is free: left stick walks, right stick looks, L / R go down and up. */
#include <math.h>
#include <psp2/ctrl.h>
#include <psp2/display.h>
#include <psp2/gxm.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vitashark.h>

int _newlib_heap_size_user = 48 * 1024 * 1024;

#define W 960
#define H 544
#define BUFS 3
#define DIR "ux0:data/scarface-sala"
#define UP(x, a) (((x) + ((a) - 1)) & ~((a) - 1))
#define CDRAM SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW
#define MAIN SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_NC_RW

/* ------------------------------------------------------------------ log and text */
static void say(const char *f, ...)
{
    char s[512];
    va_list v;
    va_start(v, f);
    int n = vsnprintf(s, sizeof s - 1, f, v);
    va_end(v);
    if (n < 0) return;
    if (n > (int)sizeof s - 2) n = sizeof s - 2;
    s[n++] = '\n';
    SceUID d = sceIoOpen(DIR "/resultado.txt", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0777);   /* closed every time: kept after a crash */
    if (d >= 0) { sceIoWrite(d, s, n); sceIoClose(d); }
}

/* 5 x 7 letters, a byte per column, the low bit on top */
static const struct { char c; uint8_t col[5]; } font[] = {
    {'%', {0x23, 0x13, 0x08, 0x64, 0x62}}, {'(', {0, 0x1C, 0x22, 0x41, 0}}, {')', {0, 0x41, 0x22, 0x1C, 0}},
    {'+', {0x08, 0x08, 0x3E, 0x08, 0x08}}, {',', {0, 0x50, 0x30, 0, 0}}, {'-', {0x08, 0x08, 0x08, 0x08, 0x08}},
    {'.', {0, 0x60, 0x60, 0, 0}}, {'/', {0x20, 0x10, 0x08, 0x04, 0x02}}, {':', {0, 0x36, 0x36, 0, 0}},
    {'=', {0x14, 0x14, 0x14, 0x14, 0x14}}, {'_', {0x40, 0x40, 0x40, 0x40, 0x40}},
    {'0', {0x3E, 0x51, 0x49, 0x45, 0x3E}}, {'1', {0, 0x42, 0x7F, 0x40, 0}}, {'2', {0x42, 0x61, 0x51, 0x49, 0x46}},
    {'3', {0x21, 0x41, 0x45, 0x4B, 0x31}}, {'4', {0x18, 0x14, 0x12, 0x7F, 0x10}}, {'5', {0x27, 0x45, 0x45, 0x45, 0x39}},
    {'6', {0x3C, 0x4A, 0x49, 0x49, 0x30}}, {'7', {0x01, 0x71, 0x09, 0x05, 0x03}}, {'8', {0x36, 0x49, 0x49, 0x49, 0x36}},
    {'9', {0x06, 0x49, 0x49, 0x29, 0x1E}}, {'A', {0x7E, 0x11, 0x11, 0x11, 0x7E}}, {'B', {0x7F, 0x49, 0x49, 0x49, 0x36}},
    {'C', {0x3E, 0x41, 0x41, 0x41, 0x22}}, {'D', {0x7F, 0x41, 0x41, 0x22, 0x1C}}, {'E', {0x7F, 0x49, 0x49, 0x49, 0x41}},
    {'F', {0x7F, 0x09, 0x09, 0x09, 0x01}}, {'G', {0x3E, 0x41, 0x49, 0x49, 0x7A}}, {'H', {0x7F, 0x08, 0x08, 0x08, 0x7F}},
    {'I', {0, 0x41, 0x7F, 0x41, 0}}, {'J', {0x20, 0x40, 0x41, 0x3F, 0x01}}, {'K', {0x7F, 0x08, 0x14, 0x22, 0x41}},
    {'L', {0x7F, 0x40, 0x40, 0x40, 0x40}}, {'M', {0x7F, 0x02, 0x0C, 0x02, 0x7F}}, {'N', {0x7F, 0x04, 0x08, 0x10, 0x7F}},
    {'O', {0x3E, 0x41, 0x41, 0x41, 0x3E}}, {'P', {0x7F, 0x09, 0x09, 0x09, 0x06}}, {'Q', {0x3E, 0x41, 0x51, 0x21, 0x5E}},
    {'R', {0x7F, 0x09, 0x19, 0x29, 0x46}}, {'S', {0x46, 0x49, 0x49, 0x49, 0x31}}, {'T', {0x01, 0x01, 0x7F, 0x01, 0x01}},
    {'U', {0x3F, 0x40, 0x40, 0x40, 0x3F}}, {'V', {0x1F, 0x20, 0x40, 0x20, 0x1F}}, {'W', {0x3F, 0x40, 0x38, 0x40, 0x3F}},
    {'X', {0x63, 0x14, 0x08, 0x14, 0x63}}, {'Y', {0x07, 0x08, 0x70, 0x08, 0x07}}, {'Z', {0x61, 0x51, 0x49, 0x45, 0x43}}};

static void text(uint32_t *px, int stride, int w, int h, int x, int y, int size, uint32_t colour, const char *s)
{
    for (int x0 = x; *s; s++, x += 6 * size) {
        char c = *s >= 'a' && *s <= 'z' ? *s - 32 : *s;
        if (c == '\n') { x = x0 - 6 * size; y += 9 * size; continue; }
        for (unsigned k = 0; k < sizeof font / sizeof *font; k++) {
            if (font[k].c != c) continue;
            for (int i = 0; i < 5 * size; i++)
                for (int j = 0; j < 7 * size; j++)
                    if (font[k].col[i / size] >> (j / size) & 1 && x + i < w && y + j < h) px[(y + j) * stride + x + i] = colour;
        }
    }
}

/* a message without the GPU, then the end: START leaves */
static void stop(const char *f, ...)
{
    char s[512];
    va_list v;
    va_start(v, f);
    vsnprintf(s, sizeof s, f, v);
    va_end(v);
    say("PAROU: %s", s);
    SceUID id = sceKernelAllocMemBlock("aviso", CDRAM, UP(W * H * 4, 256 * 1024), NULL);
    void *mem = NULL;
    if (id >= 0 && sceKernelGetMemBlockBase(id, &mem) >= 0) {
        uint32_t *px = mem;
        for (int i = 0; i < W * H; i++) px[i] = 0xFF301008u;
        text(px, W, W, H, 40, 60, 3, 0xFFFFFFFFu, "SALA DO SCARFACE: PAROU");
        text(px, W, W, H, 40, 130, 2, 0xFF80E0FFu, s);
        text(px, W, W, H, 40, 480, 2, 0xFFFFFFFFu, "START: SAIR   (DETALHES EM " DIR "/RESULTADO.TXT)");
        SceDisplayFrameBuf fb = {sizeof fb, mem, W, SCE_DISPLAY_PIXELFORMAT_A8B8G8R8, W, H};
        sceDisplaySetFrameBuf(&fb, SCE_DISPLAY_SETBUF_NEXTFRAME);
    }
    for (;;) {
        SceCtrlData p;
        memset(&p, 0, sizeof p);
        sceCtrlPeekBufferPositive(0, &p, 1);
        if (p.buttons & SCE_CTRL_START) break;
        sceDisplayWaitVblankStart();
    }
    sceKernelExitProcess(0);
}

#define MUST(what, call) do { int e_ = (call); if (e_ < 0) stop("%s\nERRO %08X", what, (unsigned)e_); } while (0)

/* ------------------------------------------------------------------ GPU */
static SceGxmContext *ctx;
static SceGxmShaderPatcher *patcher;
static SceGxmRenderTarget *target;
static SceGxmColorSurface surf[BUFS];
static SceGxmSyncObject *sync[BUFS];
static SceGxmDepthStencilSurface depth;
static void *screen[BUFS];
static unsigned vram_used, main_used;

static void *gpu_mem(SceKernelMemBlockType type, size_t n, const char *what)
{
    n = type == CDRAM ? UP(n, 256 * 1024) : UP(n, 4096);
    void *p = NULL;
    SceUID id = sceKernelAllocMemBlock(what, type, n, NULL);
    if (id < 0) stop("SEM MEMORIA: %s, %u KB\nERRO %08X", what, (unsigned)(n >> 10), (unsigned)id);
    MUST(what, sceKernelGetMemBlockBase(id, &p));
    MUST(what, sceGxmMapMemory(p, n, SCE_GXM_MEMORY_ATTRIB_RW));
    if (type == CDRAM) vram_used += n; else main_used += n;
    return p;
}

static void *code_mem(size_t n, int fragment, unsigned *offset, const char *what)
{
    void *p = NULL;
    SceUID id = sceKernelAllocMemBlock(what, MAIN, UP(n, 4096), NULL);
    MUST(what, id);
    MUST(what, sceKernelGetMemBlockBase(id, &p));
    MUST(what, fragment ? sceGxmMapFragmentUsseMemory(p, UP(n, 4096), offset) : sceGxmMapVertexUsseMemory(p, UP(n, 4096), offset));
    return p;
}

typedef struct { void *mem; } Shown;
static volatile unsigned shown_frames;

static void show(const void *d)
{
    SceDisplayFrameBuf fb = {sizeof fb, ((const Shown *)d)->mem, W, SCE_DISPLAY_PIXELFORMAT_A8B8G8R8, W, H};
    sceDisplaySetFrameBuf(&fb, SCE_DISPLAY_SETBUF_NEXTFRAME);
    sceDisplayWaitVblankStart();
    shown_frames++;
}

static void *host_alloc(void *u, unsigned n) { (void)u; return malloc(n); }
static void host_free(void *u, void *p) { (void)u; free(p); }

static void gpu_start(void)
{
    SceGxmInitializeParams ip;
    memset(&ip, 0, sizeof ip);
    ip.displayQueueMaxPendingCount = BUFS - 1;
    ip.displayQueueCallback = show;
    ip.displayQueueCallbackDataSize = sizeof(Shown);
    ip.parameterBufferSize = SCE_GXM_DEFAULT_PARAMETER_BUFFER_SIZE;
    MUST("sceGxmInitialize", sceGxmInitialize(&ip));

    SceGxmContextParams cp;
    memset(&cp, 0, sizeof cp);
    cp.hostMem = malloc(SCE_GXM_MINIMUM_CONTEXT_HOST_MEM_SIZE);
    cp.hostMemSize = SCE_GXM_MINIMUM_CONTEXT_HOST_MEM_SIZE;
    cp.vdmRingBufferMem = gpu_mem(MAIN, SCE_GXM_DEFAULT_VDM_RING_BUFFER_SIZE, "vdm");
    cp.vdmRingBufferMemSize = SCE_GXM_DEFAULT_VDM_RING_BUFFER_SIZE;
    cp.vertexRingBufferMem = gpu_mem(MAIN, SCE_GXM_DEFAULT_VERTEX_RING_BUFFER_SIZE, "vertex ring");
    cp.vertexRingBufferMemSize = SCE_GXM_DEFAULT_VERTEX_RING_BUFFER_SIZE;
    cp.fragmentRingBufferMem = gpu_mem(MAIN, SCE_GXM_DEFAULT_FRAGMENT_RING_BUFFER_SIZE, "fragment ring");
    cp.fragmentRingBufferMemSize = SCE_GXM_DEFAULT_FRAGMENT_RING_BUFFER_SIZE;
    cp.fragmentUsseRingBufferMem = code_mem(SCE_GXM_DEFAULT_FRAGMENT_USSE_RING_BUFFER_SIZE, 1, &cp.fragmentUsseRingBufferOffset, "usse ring");
    cp.fragmentUsseRingBufferMemSize = SCE_GXM_DEFAULT_FRAGMENT_USSE_RING_BUFFER_SIZE;
    if (!cp.hostMem) stop("SEM MEMORIA: CONTEXTO");
    MUST("sceGxmCreateContext", sceGxmCreateContext(&cp, &ctx));

    SceGxmShaderPatcherParams pp;
    memset(&pp, 0, sizeof pp);
    pp.hostAllocCallback = host_alloc;
    pp.hostFreeCallback = host_free;
    pp.bufferMemSize = pp.vertexUsseMemSize = pp.fragmentUsseMemSize = 128 * 1024;
    pp.bufferMem = gpu_mem(MAIN, pp.bufferMemSize, "patcher");
    pp.vertexUsseMem = code_mem(pp.vertexUsseMemSize, 0, &pp.vertexUsseOffset, "vertex code");
    pp.fragmentUsseMem = code_mem(pp.fragmentUsseMemSize, 1, &pp.fragmentUsseOffset, "fragment code");
    MUST("sceGxmShaderPatcherCreate", sceGxmShaderPatcherCreate(&pp, &patcher));

    SceGxmRenderTargetParams rp;
    memset(&rp, 0, sizeof rp);
    rp.width = W;
    rp.height = H;
    rp.scenesPerFrame = 1;
    rp.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
    rp.driverMemBlock = -1;
    MUST("sceGxmCreateRenderTarget", sceGxmCreateRenderTarget(&rp, &target));
    for (int i = 0; i < BUFS; i++) {
        screen[i] = gpu_mem(CDRAM, W * H * 4, "tela");
        memset(screen[i], 0, W * H * 4);
        MUST("sceGxmColorSurfaceInit", sceGxmColorSurfaceInit(&surf[i], SCE_GXM_COLOR_FORMAT_A8B8G8R8, SCE_GXM_COLOR_SURFACE_LINEAR,
             SCE_GXM_COLOR_SURFACE_SCALE_NONE, SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, W, H, W, screen[i]));
        MUST("sceGxmSyncObjectCreate", sceGxmSyncObjectCreate(&sync[i]));
    }
    void *z = gpu_mem(MAIN, UP(W, 32) * UP(H, 32) * 4, "profundidade");
    MUST("sceGxmDepthStencilSurfaceInit", sceGxmDepthStencilSurfaceInit(&depth, SCE_GXM_DEPTH_STENCIL_FORMAT_S8D24,
         SCE_GXM_DEPTH_STENCIL_SURFACE_TILED, UP(W, 32), z, NULL));
}

/* ------------------------------------------------------------------ shaders */
typedef struct { int16_t p[4], uv[2]; uint8_t c[4]; } Vertex;            /* as in room.bin */

static const char vertex_source[] =
    "void main(float3 aPos, float2 aUv, float4 aCol,\n"
    "          uniform float4 uX, uniform float4 uY, uniform float4 uZ, uniform float4 uT, uniform float4 uScale,\n"
    "          float4 out oPos : POSITION, float2 out oUv : TEXCOORD0, float4 out oCol : COLOR)\n"
    "{\n"
    "    float3 p = aPos * uScale.x;\n"
    "    oPos = uX * p.x + uY * p.y + uZ * p.z + uT;\n"
    "    oUv = aUv * uScale.y;\n"
    "    oCol = aCol;\n"
    "}\n";
/* 255 / 128 and 255 * 255 / (128 * 128): in the game's colours and alphas 128 is one */
static const char fragment_source[] =
    "float4 main(float2 oUv : TEXCOORD0, float4 oCol : COLOR, uniform sampler2D uTex, uniform float4 uPar) : COLOR\n"
    "{\n"
    "    float4 t = tex2D(uTex, oUv);\n"
    "    float a = t.a * oCol.a * 3.96881;\n"
    "    float3 c = saturate(t.rgb * oCol.rgb * 1.9921875);\n"
    "    %s\n"
    "    return float4(c%s, saturate(a));\n"
    "}\n";

static SceGxmVertexProgram *vprog;
static SceGxmFragmentProgram *fprog[5][2];                             /* state, cut by alpha */
static const SceGxmProgramParameter *uX, *uY, *uZ, *uT, *uScale, *uPar[5][2];
static unsigned uTex[5][2];

static void shark_says(const char *m, shark_log_level l, int line) { say("shader %d, linha %d: %s", (int)l, line, m); }

static SceGxmProgram *compile(const char *src, int fragment)
{
    uint32_t n = strlen(src);
    SceGxmProgram *p = shark_compile_shader_extended(src, &n, fragment ? SHARK_FRAGMENT_SHADER : SHARK_VERTEX_SHADER, SHARK_OPT_DEFAULT, 0, 0, 0);
    SceGxmProgram *q = p && n ? malloc(n) : NULL;
    if (!q) stop("UM SHADER NAO COMPILOU");
    memcpy(q, p, n);
    shark_clear_output();
    MUST("sceGxmProgramCheck", sceGxmProgramCheck(q));
    return q;
}

static const SceGxmProgramParameter *param(const SceGxmProgram *p, const char *name, int needed)
{
    const SceGxmProgramParameter *q = sceGxmProgramFindParameterByName(p, name);
    if (!q && needed) stop("FALTA %s NO SHADER", name);
    return q;
}

static void shaders_start(void)
{
    int e = shark_init(NULL);
    if (e < 0) e = shark_init("ur0:data/external/libshacccg.suprx");
    if (e < 0)
        stop("FALTA O COMPILADOR DE SHADERS NO VITA:\nUR0:DATA/LIBSHACCCG.SUPRX  (ERRO %08X)\n\n"
             "O APLICATIVO SHARKBR33D EXTRAI ESSE ARQUIVO\nDO PROPRIO VITA. DEPOIS ABRA ESTE DE NOVO.", (unsigned)e);
    shark_install_log_cb(shark_says);
    SceInt64 t = sceKernelGetProcessTimeWide();
    SceGxmProgram *vs = compile(vertex_source, 0);
    SceGxmShaderPatcherId vid, fid;
    MUST("registro do vertex shader", sceGxmShaderPatcherRegisterProgram(patcher, vs, &vid));
    SceGxmVertexAttribute at[3];
    memset(at, 0, sizeof at);
    const char *const names[3] = {"aPos", "aUv", "aCol"};
    const uint8_t off[3] = {0, 8, 12}, count[3] = {3, 2, 4}, fmt[3] = {SCE_GXM_ATTRIBUTE_FORMAT_S16, SCE_GXM_ATTRIBUTE_FORMAT_S16, SCE_GXM_ATTRIBUTE_FORMAT_U8N};
    for (int i = 0; i < 3; i++) {
        at[i].offset = off[i];
        at[i].format = fmt[i];
        at[i].componentCount = count[i];
        at[i].regIndex = sceGxmProgramParameterGetResourceIndex(param(vs, names[i], 1));
    }
    const SceGxmVertexStream st = {sizeof(Vertex), SCE_GXM_INDEX_SOURCE_INDEX_16BIT};
    MUST("vertex program", sceGxmShaderPatcherCreateVertexProgram(patcher, vid, at, 3, &st, 1, &vprog));
    uX = param(vs, "uX", 1); uY = param(vs, "uY", 1); uZ = param(vs, "uZ", 1); uT = param(vs, "uT", 1); uScale = param(vs, "uScale", 1);

    static const char *const times[5] = {"", "", " * uPar.y", " * saturate(a)", " * uPar.y"};
    for (int k = 0; k < 5; k++)
        for (int cut = 0; cut < 2; cut++) {
            char src[1024];
            snprintf(src, sizeof src, fragment_source, cut ? "if (a * 128.0 < uPar.x) discard;" : "", times[k]);
            SceGxmProgram *fs = compile(src, 1);
            MUST("registro do fragment shader", sceGxmShaderPatcherRegisterProgram(patcher, fs, &fid));
            SceGxmBlendInfo b;
            memset(&b, 0, sizeof b);
            b.colorMask = SCE_GXM_COLOR_MASK_ALL;
            b.colorFunc = b.alphaFunc = k > 2 ? SCE_GXM_BLEND_FUNC_REVERSE_SUBTRACT : SCE_GXM_BLEND_FUNC_ADD;
            b.colorSrc = b.alphaSrc = k == 1 ? SCE_GXM_BLEND_FACTOR_SRC_ALPHA : SCE_GXM_BLEND_FACTOR_ONE;
            b.colorDst = b.alphaDst = k == 1 ? SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : SCE_GXM_BLEND_FACTOR_ONE;
            MUST("fragment program", sceGxmShaderPatcherCreateFragmentProgram(patcher, fid, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                 SCE_GXM_MULTISAMPLE_NONE, k ? &b : NULL, vs, &fprog[k][cut]));
            uPar[k][cut] = param(fs, "uPar", 0);
            uTex[k][cut] = sceGxmProgramParameterGetResourceIndex(param(fs, "uTex", 1));
        }
    say("shaders: 11 compilados em %d ms", (int)((sceKernelGetProcessTimeWide() - t) / 1000));
    /* the compiler stays loaded (3 MB): unloading it has crashed in another port */
}

/* ------------------------------------------------------------------ the room */
typedef struct { char magic[4]; uint32_t version, textures, draws, vertices, indices, at_tex, at_draw, at_vtx, at_idx, at_px, px_size; float view[16], lens[4]; } Head;
typedef struct { uint16_t w, h; uint32_t px, pal; } TexRow;
typedef struct {
    uint32_t v0, vn, i0, in, tex, state;
    float limit, fix, scale, uv_scale, origin[3], zero, world[16];
} Draw;

static Head head;
static Draw *draws;
static SceGxmTexture *tex;
static Vertex *vtx;
static uint16_t *idx;

static void part(SceUID f, uint32_t at, void *to, size_t n)
{
    enum { STEP = 256 * 1024 };                                       /* the card reads into cached memory, then it is copied */
    char *b = malloc(STEP);
    if (!b) stop("SEM MEMORIA PARA LER A SALA");
    MUST("leitura da sala", (int)sceIoLseek32(f, (long)at, SCE_SEEK_SET));
    for (size_t o = 0; o < n;) {
        size_t m = n - o < STEP ? n - o : STEP;
        int got = sceIoRead(f, b, m);
        if (got != (int)m) stop("A SALA NO VPK ESTA INCOMPLETA");
        memcpy((char *)to + o, b, m);
        o += m;
    }
    free(b);
}

static void room_load(void)
{
    SceUID f = sceIoOpen("app0:room.bin", SCE_O_RDONLY, 0);
    MUST("app0:room.bin", f);
    part(f, 0, &head, sizeof head);
    if (memcmp(head.magic, "ROOM", 4) || head.version != 1) stop("ROOM.BIN DE OUTRA VERSAO");
    TexRow *t = malloc(head.textures * sizeof *t);
    draws = malloc(head.draws * sizeof *draws);
    tex = calloc(head.textures, sizeof *tex);
    if (!t || !draws || !tex) stop("SEM MEMORIA PARA A SALA");
    part(f, head.at_tex, t, head.textures * sizeof *t);
    part(f, head.at_draw, draws, head.draws * sizeof *draws);
    vtx = gpu_mem(MAIN, head.vertices * sizeof *vtx, "vertices");
    idx = gpu_mem(MAIN, head.indices * sizeof *idx, "indices");
    uint8_t *px = gpu_mem(CDRAM, head.px_size, "texturas");
    part(f, head.at_vtx, vtx, head.vertices * sizeof *vtx);
    part(f, head.at_idx, idx, head.indices * sizeof *idx);
    part(f, head.at_px, px, head.px_size);
    sceIoClose(f);
    for (uint32_t i = 0; i < head.textures; i++) {
        MUST("textura", sceGxmTextureInitLinear(&tex[i], px + t[i].px, SCE_GXM_TEXTURE_FORMAT_P8_ABGR, t[i].w, t[i].h, 0));
        MUST("paleta", sceGxmTextureSetPalette(&tex[i], px + t[i].pal));
        sceGxmTextureSetMinFilter(&tex[i], SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetMagFilter(&tex[i], SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetUAddrMode(&tex[i], SCE_GXM_TEXTURE_ADDR_REPEAT);
        sceGxmTextureSetVAddrMode(&tex[i], SCE_GXM_TEXTURE_ADDR_REPEAT);
    }
    free(t);
    say("sala: %u texturas, %u desenhos, %u vertices, %u indices", (unsigned)head.textures, (unsigned)head.draws, (unsigned)head.vertices, (unsigned)head.indices);
}

/* ------------------------------------------------------------------ a frame */
typedef float M4[4][4];

static void mul(M4 o, const M4 a, const M4 b)
{
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) o[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j] + a[i][3] * b[3][j];
}

#define PANEL_W 512
#define PANEL_H 128
static uint32_t *panel_px;
static SceGxmTexture panel_tex;
static Vertex *flat;                                                   /* the panel's four corners */
static uint16_t *flat_idx;
static int panel_on = 1;
static unsigned drawn_triangles, drawn_calls;

static void panel_start(void)
{
    panel_px = gpu_mem(MAIN, PANEL_W * PANEL_H * 4, "painel");
    flat = gpu_mem(MAIN, 4096, "cantos");
    flat_idx = (uint16_t *)(flat + 8);
    for (int i = 0; i < 4; i++) {
        flat[i] = (Vertex){{(int16_t)(i & 1 ? PANEL_W : 0), (int16_t)(i & 2 ? PANEL_H : 0), 0, 0}, {i & 1, i >> 1}, {128, 128, 128, 128}};
        flat_idx[i] = i;
    }
    MUST("painel", sceGxmTextureInitLinear(&panel_tex, panel_px, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, PANEL_W, PANEL_H, 0));
}

static void panel_write(const char *s)
{
    for (int i = 0; i < PANEL_W * PANEL_H; i++) panel_px[i] = 0x50000000u;
    text(panel_px, PANEL_W, PANEL_W, PANEL_H, 8, 8, 2, 0x80FFFFFFu, s);
}

static void set_vertex(const M4 m, float scale, float uv_scale)
{
    void *u;
    const float s[4] = {scale, uv_scale, 0, 0};
    if (sceGxmReserveVertexDefaultUniformBuffer(ctx, &u) < 0) return;
    sceGxmSetUniformDataF(u, uX, 0, 4, m[0]);
    sceGxmSetUniformDataF(u, uY, 0, 4, m[1]);
    sceGxmSetUniformDataF(u, uZ, 0, 4, m[2]);
    sceGxmSetUniformDataF(u, uT, 0, 4, m[3]);
    sceGxmSetUniformDataF(u, uScale, 0, 4, s);
}

static void set_fragment(int state, int cut, float limit, float fix)
{
    void *u;
    const float p[4] = {limit, fix, 0, 0};
    sceGxmSetFragmentProgram(ctx, fprog[state][cut]);
    if (uPar[state][cut] && sceGxmReserveFragmentDefaultUniformBuffer(ctx, &u) >= 0) sceGxmSetUniformDataF(u, uPar[state][cut], 0, 4, p);
}

enum { ALL, NO_CUT, OPAQUE_ONLY, KINDS };
static const char *const kind_name[KINDS] = {"TUDO", "SEM RECORTE", "SO OPACO"};

static void depth_state(SceGxmDepthFunc f, int write)
{
    sceGxmSetFrontDepthFunc(ctx, f);
    sceGxmSetBackDepthFunc(ctx, f);
    sceGxmSetFrontDepthWriteEnable(ctx, write ? SCE_GXM_DEPTH_WRITE_ENABLED : SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetBackDepthWriteEnable(ctx, write ? SCE_GXM_DEPTH_WRITE_ENABLED : SCE_GXM_DEPTH_WRITE_DISABLED);
}

static void room_draw(const M4 cam, int kind)
{
    /* camera to clip: 16:9 with the height of the game's 4:3 picture, so more is seen at the sides */
    const M4 lens = {{head.lens[0] * 0.75f, 0, 0, 0}, {0, head.lens[1], 0, 0}, {0, 0, head.lens[2], 1}, {0, 0, head.lens[3], 0}};
    M4 view, vp, m;
    mul(view, *(const M4 *)head.view, cam);
    mul(vp, view, lens);
    drawn_triangles = drawn_calls = 0;
    int zw = -1;
    for (uint32_t i = 0; i < head.draws; i++) {
        const Draw *d = &draws[i];
        const int state = d->state & 15, cut = d->state >> 4 & 1, write = !(d->state >> 5 & 1);
        if (kind == OPAQUE_ONLY && (state || cut)) continue;
        if (!d->in) continue;
        M4 w;
        memcpy(w, d->world, sizeof w);
        for (int k = 0; k < 3; k++) w[3][k] += d->origin[0] * w[0][k] + d->origin[1] * w[1][k] + d->origin[2] * w[2][k];
        mul(m, (const float(*)[4])w, (const float(*)[4])vp);
        if (write != zw) depth_state(SCE_GXM_DEPTH_FUNC_LESS_EQUAL, zw = write);
        set_fragment(state, cut && kind != NO_CUT, d->limit, d->fix);
        set_vertex((const float(*)[4])m, d->scale, d->uv_scale);
        sceGxmSetFragmentTexture(ctx, uTex[state][cut && kind != NO_CUT], &tex[d->tex]);
        sceGxmSetVertexStream(ctx, 0, vtx + d->v0);
        sceGxmDraw(ctx, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, idx + d->i0, d->in);
        drawn_triangles += d->in / 3;
        drawn_calls++;
    }
}

static int back;

static void frame(const M4 cam, int kind, int *cpu, int *gpu)          /* cpu, gpu: microseconds, waits for the GPU; NULL: does not */
{
    if (cpu) sceGxmDisplayQueueFinish();                              /* or the GPU's time would hold its wait for this buffer to leave the screen */
    SceInt64 t0 = sceKernelGetProcessTimeWide();
    MUST("sceGxmBeginScene", sceGxmBeginScene(ctx, 0, target, NULL, NULL, sync[back], &surf[back], &depth));
    sceGxmSetViewport(ctx, W / 2, W / 2, H / 2, -H / 2, 0, 1);
    sceGxmSetCullMode(ctx, SCE_GXM_CULL_NONE);
    sceGxmSetVertexProgram(ctx, vprog);
    /* the last picture is under this one: a black sheet first */
    static const M4 sheet = {{2.0f / PANEL_W, 0, 0, 0}, {0, 2.0f / PANEL_H, 0, 0}, {0, 0, 0, 0}, {-1, -1, 0.5f, 1}};
    static SceGxmTexture *black;
    if (!black) {
        static SceGxmTexture t;
        uint32_t *p = (uint32_t *)flat + 512;
        for (int i = 0; i < 64; i++) p[i] = 0x80000000u;
        MUST("fundo", sceGxmTextureInitLinear(&t, p, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, 8, 8, 0));
        black = &t;
    }
    depth_state(SCE_GXM_DEPTH_FUNC_ALWAYS, 0);
    set_fragment(0, 0, 0, 1);
    set_vertex(sheet, 1, 1);
    sceGxmSetFragmentTexture(ctx, uTex[0][0], black);
    sceGxmSetVertexStream(ctx, 0, flat);
    sceGxmDraw(ctx, SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, SCE_GXM_INDEX_FORMAT_U16, flat_idx, 4);
    room_draw(cam, kind);
    if (panel_on) {
        static const M4 corner = {{2.0f / W, 0, 0, 0}, {0, -2.0f / H, 0, 0}, {0, 0, 0, 0}, {-1 + 2 * 12.0f / W, 1 - 2 * 12.0f / H, 0.5f, 1}};
        depth_state(SCE_GXM_DEPTH_FUNC_ALWAYS, 0);
        set_fragment(1, 0, 0, 1);
        set_vertex(corner, 1, 1);
        sceGxmSetFragmentTexture(ctx, uTex[1][0], &panel_tex);
        sceGxmSetVertexStream(ctx, 0, flat);
        sceGxmDraw(ctx, SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, SCE_GXM_INDEX_FORMAT_U16, flat_idx, 4);
    }
    MUST("sceGxmEndScene", sceGxmEndScene(ctx, NULL, NULL));
    SceInt64 t1 = sceKernelGetProcessTimeWide();
    if (cpu) {
        sceGxmFinish(ctx);
        *cpu = (int)(t1 - t0);
        *gpu = (int)(sceKernelGetProcessTimeWide() - t1);
    }
    sceGxmPadHeartbeat(&surf[back], sync[back]);
    const Shown d = {screen[back]};
    const int front = (back + BUFS - 1) % BUFS;
    sceGxmDisplayQueueAddEntry(sync[front], sync[back], &d);
    back = (back + 1) % BUFS;
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
}

/* ------------------------------------------------------------------ the measure */
static void save_picture(void)
{
    const uint32_t *px = screen[(back + BUFS - 1) % BUFS];            /* the one just drawn; the GPU is done with it */
    uint8_t h[54] = {'B', 'M'};
    const uint32_t v[] = {54 + W * H * 3, 0, 54, 40, W, H, 1 | 24 << 16, 0, W * H * 3};
    memcpy(h + 2, v, sizeof v);
    uint8_t *b = malloc(W * H * 3);
    if (!b) return;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint32_t c = px[(H - 1 - y) * W + x];
            uint8_t *q = b + (y * W + x) * 3;
            q[0] = c >> 16; q[1] = c >> 8; q[2] = c;
        }
    SceUID f = sceIoOpen(DIR "/tela.bmp", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
    if (f >= 0) { sceIoWrite(f, h, sizeof h); sceIoWrite(f, b, W * H * 3); sceIoClose(f); }
    say("tela.bmp: %s", f >= 0 ? "gravada" : "NAO gravada");
    free(b);
}

static int by_size(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

static void measure(const M4 still)
{
    enum { N = 240 };
    static int cpu[N], gpu[N];
    panel_on = 0;
    for (int k = 0; k < KINDS; k++) {
        for (int i = -30; i < N; i++) {
            int c, g;
            frame(still, k, &c, &g);
            if (i == -1 && k == ALL) { static int once; if (!once++) save_picture(); }
            if (i >= 0) { cpu[i] = c; gpu[i] = g; }
        }
        int64_t cs = 0, gs = 0;
        for (int i = 0; i < N; i++) { cs += cpu[i]; gs += gpu[i]; }
        qsort(cpu, N, sizeof *cpu, by_size);
        qsort(gpu, N, sizeof *gpu, by_size);
        say("%-12s GPU media %.2f ms, 95%% ate %.2f, pior %.2f | CPU media %.2f ms, 95%% ate %.2f | %u desenhos, %u triangulos", kind_name[k],
            gs / 1000.0 / N, gpu[N * 95 / 100] / 1000.0, gpu[N - 1] / 1000.0, cs / 1000.0 / N, cpu[N * 95 / 100] / 1000.0, drawn_calls, drawn_triangles);
    }
    SceInt64 t = sceKernelGetProcessTimeWide();                       /* as a game would: nobody waits for the GPU */
    unsigned n = 0;
    while (sceKernelGetProcessTimeWide() - t < 5000000) { frame(still, ALL, NULL, NULL); n++; }
    say("%-12s %.1f quadros por segundo (a tela limita a 60)", "FLUXO", n * 1e6 / (double)(sceKernelGetProcessTimeWide() - t));
    panel_on = 1;
}

int main(void)
{
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir(DIR, 0777);
    sceIoRemove(DIR "/resultado.txt");
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    say("SALA DO SCARFACE " BUILD_ID);
    scePowerSetArmClockFrequency(444);                                /* the most a normal game may ask for: no overclock */
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    scePowerSetGpuXbarClockFrequency(166);
    say("relogios: CPU %d, barramento %d, GPU %d, xbar %d MHz", scePowerGetArmClockFrequency(), scePowerGetBusClockFrequency(),
        scePowerGetGpuClockFrequency(), scePowerGetGpuXbarClockFrequency());
    gpu_start();
    say("GPU pronta");
    shaders_start();
    room_load();
    panel_start();
    say("memoria da GPU: %u KB de video, %u KB comum", vram_used >> 10, main_used >> 10);

    static const M4 still = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    measure(still);
    say("FIM DA MEDICAO");

    float x = 0, y = 0, z = 0, yaw = 0, pitch = 0;
    unsigned was = 0, frames0 = 0;
    int n = 0, turn_n = 0;
    int64_t cs = 0, gs = 0;
    SceInt64 t = sceKernelGetProcessTimeWide(), last = t;
    panel_write("MEDICAO PRONTA");
    for (;;) {
        SceCtrlData p;
        memset(&p, 0, sizeof p);
        sceCtrlPeekBufferPositive(0, &p, 1);
        const unsigned hit = p.buttons & ~was;
        was = p.buttons;
        if (hit & SCE_CTRL_START) break;
        if (hit & SCE_CTRL_SELECT) { panel_on = !panel_on; }
        if (hit & SCE_CTRL_TRIANGLE) x = y = z = yaw = pitch = 0;
        SceInt64 now = sceKernelGetProcessTimeWide();
        const float dt = (now - last) / 1e6f > 0.1f ? 0.1f : (now - last) / 1e6f;
        last = now;
#define STICK(v) (abs((v) - 128) < 24 ? 0 : ((v) - 128) / 128.0f)
        yaw += STICK(p.rx) * dt * 1.6f;
        pitch += STICK(p.ry) * dt * 1.2f;
        if (pitch > 1.4f) pitch = 1.4f;
        if (pitch < -1.4f) pitch = -1.4f;
        const float cy = cosf(yaw), sy = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch), v = 9 * dt;
        const float right = STICK(p.lx) * v, ahead = -STICK(p.ly) * v;
        x += right * cy + ahead * sy;
        z += -right * sy + ahead * cy;
        y += ((p.buttons & SCE_CTRL_RTRIGGER ? 1 : 0) - (p.buttons & SCE_CTRL_LTRIGGER ? 1 : 0)) * v;
        /* the recorded camera's space moved by (-x, -y, -z), turned by yaw, then by pitch; looking down is positive */
        const M4 move = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {-x, -y, -z, 1}};
        const M4 turn = {{cy, 0, sy, 0}, {0, 1, 0, 0}, {-sy, 0, cy, 0}, {0, 0, 0, 1}};
        const M4 tilt = {{1, 0, 0, 0}, {0, cp, -sp, 0}, {0, sp, cp, 0}, {0, 0, 0, 1}};
        M4 a, cam;
        mul(a, move, turn);
        mul(cam, (const float(*)[4])a, tilt);
        if (turn_n++ % 30) frame((const float(*)[4])cam, ALL, NULL, NULL);
        else {                                                        /* one in thirty is timed alone */
            int c, g;
            frame((const float(*)[4])cam, ALL, &c, &g);
            cs += c; gs += g; n++;
        }
        if (now - t >= 1000000 && n) {
            char s[256];
            snprintf(s, sizeof s, "GPU %.2f MS   CPU %.2f MS   %.0f FPS\n%u DESENHOS  %u TRIANGULOS\nANALOGICOS: ANDAR E OLHAR  L/R: ALTURA\nTRIANGULO: VOLTAR  SELECT: PAINEL\nSTART: SAIR",
                     gs / 1000.0 / n, cs / 1000.0 / n, (shown_frames - frames0) * 1e6 / (double)(now - t), drawn_calls, drawn_triangles);
            panel_write(s);
            t = now; frames0 = shown_frames; n = 0; cs = gs = 0;
        }
    }
    sceGxmFinish(ctx);
    sceGxmDisplayQueueFinish();
    sceKernelExitProcess(0);
    return 0;
}
