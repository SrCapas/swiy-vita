/* What scar_draw.c makes of pieces of a chain made here: the title screen's light (the sun's squares, a lamp's light), the row of squares of a setting,
   the volumes of shadows,   and which lines of text go to the sides of the wide picture */
#include "../../src/scar_draw.c"
#include "../../src/scar_pool.c"
uint8_t hle_ram[HLE_RAM_SIZE], hle_spr[0x4000];
uint64_t hle_frame;
static int bad;
void hle_die(const char *f, ...) { puts(f); exit(1); }
double hle_host_seconds(void) { return 0; }
uint32_t scar_gs_addr(int a, uint32_t b, uint32_t c, int d, int e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 0; }
static ScarItem got[64];
static uint32_t n_got;
static void made(void) { level_row(); n_got = items < 64 ? items : 64; memcpy(got, now->item, n_got * sizeof *got); }      /* before scar_draw_frame, which gives its memory back */
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); bad = 1; } } while (0)

enum { CTX = 0x200000, SHADER = 0x210000, CONST = 0x220000 };
static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void putf(uint8_t *p, float v) { memcpy(p, &v, 4); }
static void set(uint64_t reg, uint64_t v)                             /* one GS register, as a material's packet has it */
{
    uint8_t p[64] = {0};
    put32(p, 0x10000001);                                             /* DMA tag: one quadword, then DIRECT of one: put at its end */
    put32(p + 12, 0x50000001);
    memcpy(p + 16, &v, 8); memcpy(p + 24, &reg, 8);
    scar_draw_state(p, 32);
}
static void state(uint64_t alpha, uint64_t test, uint64_t mask) { set(0x42, alpha); set(0x47, test); set(0x4E, 1ull << 32); set(0x4C, mask << 32); }
static uint8_t piece[4096];
static void unpack(uint32_t *o, uint32_t addr, uint32_t rows) { put32(piece + *o, 0x6C000000u | rows << 16 | 0x8000 | addr); *o += 4; }
static void strip(uint8_t alpha)                                      /* a square 100 away, by four corners */
{
    uint32_t o = 8;
    memset(piece, 0, sizeof piece);
    unpack(&o, 0, 4); put32(piece + o, 4); { const uint64_t prim = 4ull << 47; memcpy(piece + o + 48, &prim, 8); } o += 64;
    unpack(&o, 4, 12);
    for (int k = 0; k < 4; k++, o += 48) { put32(piece + o + 28, alpha); putf(piece + o + 32, k & 1 ? 30 : -30); putf(piece + o + 36, k & 2 ? 30 : -30); putf(piece + o + 40, 100); }
    scar_draw_begin(CTX, SHADER, 1);
    scar_draw_loose(piece, o);
}
static void board(uint32_t turn)                                      /* a lamp's light 10 away, 2 wide */
{
    uint32_t o = 8;
    memset(piece, 0, sizeof piece);
    unpack(&o, 0, 4); put32(piece + o, 2); o += 64;
    unpack(&o, 4, 36);
    uint8_t *q = piece + o, *s = q + 288;
    for (int m = 0; m < 2; m++) for (int j = 0; j < 4; j++) putf(q + 64 * m + 20 * j, 1);
    for (int j = 0; j < 4; j++) { put32(s + 4 * j, 254); putf(s + 16 + 20 * j, 1); }
    putf(s + 16 + 56, 10);
    putf(s + 80, 1); putf(s + 84, 1); putf(s + 88, 1); put32(s + 96, turn);
    o += 36 * 16;
    scar_draw_begin(CTX, SHADER, LOOSE_BOARDS);
    scar_draw_loose(piece, o);
}
static int is_sheet(const ScarItem *t, int alpha) { return t->mask == 2 && t->on_top && t->no_depth_write && t->mesh->scale == 1 && t->mesh->v[0].c[3] == alpha; }
static float distance(const ScarItem *t) { return t->mesh->origin[2] + t->mesh->v[0].p[2] * t->mesh->scale; }

static void sun(uint8_t shine_now)                                    /* a wall, the end of the scenery, then twice the sun's three squares */
{
    state(0x44, 0x50000, 0); strip(128);
    set(0x43, 0x26); set(1, shine_now);
    for (int k = 0; k < 2; k++) {
        state(0x2A, 0x30000, 0x00FFFFFF); strip(0);
        state(0x2A, 0x50000, 0x00FFFFFF); strip(64);
        state(0x58, 0x30000, 0); strip(127);
    }
    made();
}

static void volume_piece(void)                                        /* two triangles of a volume of shadow: positions alone */
{
    uint32_t o = 8;
    memset(piece, 0, sizeof piece);
    unpack(&o, 0, 4); put32(piece + o, 0x8006); { const uint64_t prim = 3ull << 47; memcpy(piece + o + 48, &prim, 8); } o += 64;
    unpack(&o, 4, 6);
    for (int k = 0; k < 6; k++, o += 16) { putf(piece + o, k % 3); putf(piece + o + 4, k / 3 + (k % 3 == 1)); putf(piece + o + 8, 50 + k); putf(piece + o + 12, 1); }
    scar_draw_loose(piece, o);
}
static void shadows(void)                                             /* two people's volumes, the first in two pieces, then the scenery goes on */
{
    state(0x44, 0x50000, 0); strip(128);
    scar_draw_mesh(2, CTX, SHADER, 0); volume_piece(); volume_piece();
    scar_draw_mesh(2, CTX, SHADER, 0); volume_piece();
    strip(128);
    made();
    CHECK(n_got == 5);
    CHECK(got[0].shadow == 0 && got[1].shadow == 1 && got[2].shadow == 1 && got[3].shadow == 2 && got[4].shadow == 0);
    CHECK(got[1].mask == 3 && got[1].no_depth_write && !got[1].on_top && got[1].mesh->in == 12 && got[2].mesh->in == 6);
    CHECK(fabsf(got[2].mesh->origin[2] + got[2].mesh->v[5].p[2] * got[2].mesh->scale - 55) < 0.01f);
    CHECK(got[3].on_top && got[3].mask == 1);
    scar_draw_frame();
    made();
    CHECK(n_got == 0);
}

/* letters 0.02 wide and 0.05 high, from x on: a line may come in several pieces, as the game sends it */
static float text_x[8][16];
static void letters(const float *x, uint32_t n, float y)
{
    uint32_t o = 8;
    memset(piece, 0, sizeof piece);
    unpack(&o, 0, 4); put32(piece + o, n); o += 64;
    unpack(&o, 4, 3 * n);
    for (uint32_t k = 0; k < n; k++, o += 48) {
        for (int j = 0; j < 4; j++) put32(piece + o + 4 * j, 128);
        putf(piece + o + 32, x[k]); putf(piece + o + 36, y); putf(piece + o + 40, 0.02f); putf(piece + o + 44, 0.05f);
    }
    scar_draw_begin(CTX, SHADER, LOOSE_BOXES);
    scar_draw_loose(piece, o);
}
static float moved_by(const ScarItem *t, uint32_t k, float x) { const ScarMesh *m = t->mesh; return m->origin[0] + m->v[4 * k].p[0] * m->scale - x; }
static void text(void)
{
    float (*x)[16] = text_x;
    scar_draw_hud = 1; hud_on = hud_shown = 1;
    putf(hle_ram + CONST + 0x40 + 56, 1);                             /* text lies at 1 from the eye */
    state(0x44, 0x30000, 0);
    for (int k = 0; k < 16; k++) { x[0][k] = -0.6f + 0.025f * k; x[1][k] = -0.2f + 0.025f * k; }      /* one line from -0.6 to 0.2, in two pieces .. */
    letters(x[0], 16, -0.6f); letters(x[1], 16, -0.6f);
    x[2][0] = 0.12f; for (int k = 1; k < 6; k++) x[2][k] = 0.2f + 0.025f * k;
    x[3][0] = 0.145f; x[3][1] = 0.17f; x[3][2] = 0.2f;                /* .. a short one at the right, its letters out of order */
    letters(x[2], 6, -0.8f); letters(x[3], 3, -0.8f);
    x[4][0] = -0.9f; x[4][1] = -0.875f; x[4][2] = 0.8f;               /* two of the corners in one piece */
    letters(x[4], 3, -0.9f);
    x[5][0] = -0.9f; letters(x[5], 1, 0.5f);                          /* high up */
    static const int count[6] = {16, 16, 6, 3, 3, 1};
    static const float want[6] = {0, 0, 1 / 3.0f, 1 / 3.0f, -1 / 3.0f, 0};
    lines_aside();
    made();
    CHECK(n_got == 6);
    for (int i = 0; i < 6; i++) for (int k = 0; k < count[i]; k++) {
        const float d = moved_by(&got[i], k, x[i][k]), to = i == 4 && k == 2 ? 1 / 3.0f : want[i];
        if (fabsf(d - to) > 0.001f) { printf("FAILED: piece %d letter %d went %.3f, not %.3f\n", i, k, d, to); bad = 1; }
    }
    scar_draw_frame();
    /* a turned one (Tony's arrow in the map) goes the same way: straight to the side, whatever way it is turned */
    static const float turns[4] = {0.6f, 1.5707963f, 2.5f, 3.1415927f};
    for (int i = 0; i < 4; i++) {
        hud_on = hud_shown = 1;
        const float si = sinf(turns[i]), co = cosf(turns[i]), at[2] = {-0.7f, -0.6f}, zero = 0;
        uint8_t *m = hle_ram + CONST + 0x40;
        putf(m, co); putf(m + 4, si); putf(m + 16, -si); putf(m + 20, co); putf(m + 48, at[0]); putf(m + 52, at[1]);
        letters(&zero, 1, 0);
        lines_aside();
        made();
        CHECK(n_got == 1);
        const ScarMesh *q = got[0].mesh;
        const float x = q->origin[0] + q->v[0].p[0] * q->scale, y = q->origin[1] + q->v[0].p[1] * q->scale;
        const float sx = x * co - y * si + at[0], sy = x * si + y * co + at[1];
        if (fabsf(sx - at[0] + 1 / 3.0f) > 0.002f || fabsf(sy - at[1]) > 0.002f) { printf("FAILED: turned by %.2f it came to %.3f %.3f\n", turns[i], sx, sy); bad = 1; }
        scar_draw_frame();
    }
    { uint8_t *m = hle_ram + CONST + 0x40; putf(m, 1); putf(m + 4, 0); putf(m + 16, 0); putf(m + 20, 1); putf(m + 48, 0); putf(m + 52, 0); }
}

int main(void)
{
    scar_draw_on = 1; scar_draw_hud = 0;
    put32(hle_ram + CTX + 928, CONST); put32(hle_ram + CTX + 1044, SHADER);
    uint8_t *c = hle_ram + CONST;
    for (int j = 0; j < 4; j++) putf(c + 0x40 + 20 * j, 1);
    putf(c + 0x80, 1); putf(c + 0x80 + 20, 1); putf(c + 0x80 + 40, 1); putf(c + 0x80 + 44, 1);
    putf(c + 0x110, 320); putf(c + 0x114, -224); putf(c + 0x120, 2048); putf(c + 0x124, 2048);
    scar_draw_frame();

    for (int room = 1; room >= 0; room--) {                           /* the squares paint nothing and are counted; the glow is added by what is seen of them / 2 */
        sun(room ? 0x80 : 0x14);
        CHECK(n_got == 8);
        CHECK(is_sheet(&got[1], room ? 0x80 : 0x14));
        for (int k = 0; k < 2; k++) {
            const ScarItem *t = &got[2 + 3 * k];
            CHECK(t[0].flare == 1 && t[1].flare == 2 && t[2].flare == 3 && t[0].flare_k == k && t[1].flare_k == k && t[2].flare_k == k);
            CHECK(t[0].mask == 3 && t[0].on_top && t[1].mask == 3 && !t[1].on_top);
            CHECK(t[2].blend == 2 && t[2].mask == 1 && fabsf(t[2].fix - 0.5f) < 0.001f);
        }
        scar_draw_frame();
    }

    shadows();

    state(0x48, 0x50000, 0);
    set(0x42, 0x68); board(0x3F3); board(0x3D3); board(0x41F);
    made();
    CHECK(n_got == 3 && got[0].blend == 2);
    printf("light put by hand: at %.2f; a halo: at %.2f\n", distance(&got[0]), distance(&got[1]));
    CHECK(fabsf(distance(&got[0]) - 10) < 0.01f && fabsf(distance(&got[1]) - 9) < 0.01f);
    CHECK(fabsf(distance(&got[2]) - 10) < 0.01f);                     /* one that turns about its upright stays, whatever the third size says */

    scar_draw_frame();
    scar_draw_level(3, 5);
    made();
    CHECK(n_got == 1 && got[0].mesh->vn == 24 && got[0].mesh->in == 36);
    CHECK(got[0].mesh->v[4].c[0] > 100 && got[0].mesh->v[12].c[0] > 100 && got[0].mesh->v[16].c[0] < 50);
    for (int k = 0; k < 60; k++) scar_draw_frame();
    made();
    CHECK(n_got == 0);
    text();
    puts(bad ? "test_draw: FAILED" : "test_draw: ok");
    return bad;
}
