/* Driving through a town with more textures and meshes than the memory holds: nothing may be missing from any frame. The memory here is a small one;
   every texture and mesh is made up. Then scar_pool.c alone, against a map of what is taken */
#define SCAR_VIDEO_BYTES (3u << 20)
#define SCAR_MAIN_BYTES (3u << 20)
#include "../../src/scar_draw.c"
#include "../../src/scar_pool.c"
uint8_t hle_ram[HLE_RAM_SIZE], hle_spr[0x4000];
uint64_t hle_frame;
static int bad;
void hle_die(const char *f, ...) { puts(f); exit(1); }
double hle_host_seconds(void) { return 0; }
/* the places of a GS page do not matter here: written and read by the same rule */
uint32_t scar_gs_addr(int psm, uint32_t bp, uint32_t bw, int x, int y) { return psm == 0 ? bp * 64 + (uint32_t)(y * (int)bw * 64 + x) : (uint32_t)(y * (int)bw * 64 + x); }
static void put32(uint32_t a, uint32_t v) { memcpy(hle_ram + a, &v, 4); }
static void put64(uint32_t a, uint64_t v) { memcpy(hle_ram + a, &v, 8); }
#define CHECK(x) do { if (!(x)) { if (bad++ < 12) printf("FAILED line %d: %s\n", __LINE__, #x); } } while (0)

enum { PLACES = 700, STEP = 0x6000, FROM = 0x400000 };
static void place(uint32_t k, uint32_t seed)                          /* a material, its texture of 128 x 128 with a palette, and a mesh */
{
    const uint32_t s = FROM + k * STEP, o = s + 0x100, c = s + 0x200, pal = s + 0x400, px = s + 0x800, m = s + 0x4800;
    memset(hle_ram + s, 0, STEP);
    put32(s, 0x7FD3B0); put32(s + 16, o);
    const uint64_t tex0 = 0x100 | 2ull << 14 | 0x13ull << 20 | 7ull << 26 | 7ull << 30 | (uint64_t)(0x100 + 64) << 37;
    put32(o, 0x7FDEE0); put32(o + 0x0C, seed); put32(o + 0x20, pal); put64(o + 0x28, tex0); put32(o + 0x90, c);
    uint32_t a = c;
    for (int i = 0; i < 2; i++) {                                     /* the pixels, then the palette */
        const uint64_t w = i ? 16 : 128, form = i ? 0 : 0x13;
        put32(a, 0x10000003); a += 16;
        put64(a, (0x100ull + (i ? 64 : 0)) << 32 | (uint64_t)(i ? 1 : 2) << 48 | form << 56); put64(a + 8, 0x50);
        put64(a + 16, 0); put64(a + 24, 0x51);
        put64(a + 32, w | w << 32); put64(a + 40, 0x52);
        a += 48;
        put32(a, 0x30000000 | (i ? 64 : 1024)); put32(a + 4, i ? pal : px); a += 16;
    }
    put32(a, 0x70000000);
    for (int i = 0; i < 256; i++) put32(pal + 4 * i, seed * 0x10101 + (uint32_t)i);
    memset(hle_ram + px, (int)(seed & 255), 128 * 128);
    a = m;                                                            /* 80 vertices in a strip */
    put32(a, 0x6C048000); put32(a + 4, 80); { const float f[8] = {0, 0, 0, 1, 1.0f / 256, 1, 1, 1}; memcpy(hle_ram + a + 20, f, 32); } put64(a + 52, 4ull << 47); a += 68;
    put32(a, 0x69008001 | 80 << 16); a += 4;
    for (int i = 0; i < 80; i++, a += 6) { const int16_t p[3] = {(int16_t)i, (int16_t)(i & 1), (int16_t)seed}; memcpy(hle_ram + a, p, 6); }
}
#define MESH_BYTES (4 + 64 + 4 + 480)

static uint32_t missing, wrong;
static void ask(uint32_t k, uint32_t seed)
{
    const uint32_t s = FROM + k * STEP;
    const ScarTexture *t = texture_get(s);
    const ScarMesh *m = mesh_get(s + 0x4800, MESH_BYTES);
    if (!t || !m || !m->in) { missing++; return; }
    for (int i = 0; i < 128 * 128; i += 997) if (t->px[i] != (seed & 255)) wrong++;
    if (t->pal[7] != seed * 0x10101 + 7) wrong++;
    if (m->vn != 80 || m->in != 78 * 3 || m->v[41].p[0] != 41 || m->v[41].p[2] != (int16_t)seed) wrong++;
}

static void pool_alone(void)
{
    static ScarPool p;
    static uint8_t map[1 << 14];                                      /* a byte for 64: 0 free, 1 taken, 2 waiting */
    static struct { uint32_t at, n; } it[600];
    uint32_t n = 0, r = 1, refused = 0;
    scar_pool_start(&p, sizeof map * 64);
    for (uint32_t f = 0; f < 60000; f++) {
        r = r * 1664525u + 1013904223u;
        if ((r >> 28) < 9 && n < 600) {
            const uint32_t want = (r >> 8) % 9000 + 1;
            const size_t at = scar_pool_take(&p, want);
            if (at == SCAR_POOL_NONE) refused++;
            else {
                CHECK(!(at & 63) && at + want <= sizeof map * 64);
                for (uint32_t q = (uint32_t)at / 64; q < (at + want + 63) / 64; q++) { CHECK(!map[q]); map[q] = 1; }
                it[n].at = (uint32_t)at; it[n++].n = want;
            }
        } else if (n) {
            const uint32_t k = (r >> 8) % n;
            CHECK(scar_pool_give(&p, it[k].at, it[k].n, f));
            for (uint32_t q = it[k].at / 64; q < (it[k].at + it[k].n + 63) / 64; q++) map[q] = 0;       /* (it may not come back before it waited: below) */
            it[k] = it[--n];
        }
        scar_pool_frame(&p, f);
    }
    while (n) { n--; scar_pool_give(&p, it[n].at, it[n].n, 60000); }
    const uint32_t left = p.left;
    scar_pool_frame(&p, 60000 + SCAR_POOL_WAIT - 1);
    CHECK(p.left <= left + 9100 * SCAR_POOL_WAIT);                    /* not yet .. */
    scar_pool_frame(&p, 60000 + SCAR_POOL_WAIT);
    CHECK(p.spans == 1 && p.left == p.cap && refused > 0);            /* .. now all of it, in one piece again */
    CHECK(scar_pool_take(&p, p.cap) == 0 && scar_pool_take(&p, 1) == SCAR_POOL_NONE);
}

int main(void)
{
    scar_draw_on = 1; scar_draw_hud = 0;
    for (uint32_t k = 0; k < PLACES; k++) place(k, k + 1);
    for (uint32_t f = 0; f < 4000; f++) {                             /* 40 places seen, a new one every second frame; there and back */
        const uint32_t at = f / 2 % (2 * (PLACES - 40)), first = at < PLACES - 40 ? at : 2 * (PLACES - 40) - at;
        for (uint32_t k = first; k < first + 40; k++) ask(k, k + 1);
        scar_draw_frame();
    }
    printf("driving: %u missing, %u wrong, emptied %u times, given up %u, most memory %u and %u KB\n", missing, wrong, (unsigned)st.resets, (unsigned)st.dropped,
           (pool[1].cap - pool[1].low) >> 10, (pool[0].cap - pool[0].low) >> 10);
    CHECK(!missing && !wrong && !st.resets && st.dropped);
    /* the game puts other things in the same places: the old ones' memory comes back */
    const uint32_t made = (uint32_t)st.made_tex;
    for (uint32_t f = 0; f < 1500; f++) {
        const uint32_t k = f % 20;
        if (f % 3 == 0) place(k, f + 1000);
        ask(k, f % 3 == 0 ? f + 1000 : (uint32_t)(hle_ram[FROM + k * STEP + 0x10C] | hle_ram[FROM + k * STEP + 0x10D] << 8));
        scar_draw_frame();
    }
    printf("other things in the same places: %u textures made, %u missing, %u wrong, emptied %u times\n", (unsigned)st.made_tex - made, missing, wrong, (unsigned)st.resets);
    CHECK(!missing && !wrong && !st.resets);
    /* more in one picture than there is room for: the game goes on, and is whole again after it */
    for (uint32_t f = 0; f < 100; f++) { for (uint32_t k = 0; k < 400; k++) ask(k + 100, k + 101); scar_draw_frame(); }
    printf("too much at once: %u missing in 100 frames\n", missing);
    CHECK(missing && !wrong);
    for (uint32_t f = 0; f < 40; f++) { ask(650, 651); scar_draw_frame(); }
    missing = 0;
    for (uint32_t f = 0; f < 200; f++) { for (uint32_t k = 0; k < 40; k++) ask(k + 600, k + 601); scar_draw_frame(); }
    CHECK(!missing && !wrong);
    pool_alone();
    puts(bad ? "test_room: FAILED" : "test_room: ok");
    return bad != 0;
}
