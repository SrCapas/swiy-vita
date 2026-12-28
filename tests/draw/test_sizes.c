/* scar_draw_smaller: the smaller sizes of a texture must be, byte by byte, those of the plain way it was first written in (here as it was). */
#include "../../src/scar_draw.c"
#include "../../src/scar_pool.c"
#include <time.h>
uint8_t hle_ram[HLE_RAM_SIZE], hle_spr[0x4000];
uint64_t hle_frame;
void hle_die(const char *f, ...) { puts(f); exit(1); }
double hle_host_seconds(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
uint32_t scar_gs_addr(int a, uint32_t b, uint32_t c, int d, int e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 0; }
static uint32_t seed = 1;
static uint32_t any(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }

static void smaller_before(ScarTexture *t)
{
    static uint16_t near[1 << 15];                                    /* the palette's entry for a colour (4 bits each, alpha 3), + 1 */
    uint8_t *from = t->px, *to = t->px + t->w * t->h;
    uint32_t w = t->w, h = t->h;
    static uint32_t pal[256];
    memcpy(pal, t->pal, sizeof pal);                                  /* (the GPU's memory is slow to read) */
    memset(near, 0, sizeof near);
    for (int l = 1; l < t->levels; l++, from = to, to += w * h) {
        const uint32_t was = w;
        w /= 2; h /= 2;
        for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) {
            const uint32_t c[4] = {pal[from[2 * y * was + 2 * x]], pal[from[2 * y * was + 2 * x + 1]], pal[from[(2 * y + 1) * was + 2 * x]], pal[from[(2 * y + 1) * was + 2 * x + 1]]};
            uint32_t s[4] = {0, 0, 0, 0}, weight = 0;
            for (int k = 0; k < 4; k++) {
                const uint32_t a = (c[k] >> 24) + 1;                  /* what cannot be seen does not colour the edge */
                weight += a;
                for (int j = 0; j < 3; j++) s[j] += (c[k] >> 8 * j & 255) * a;
            }
            for (int j = 0; j < 3; j++) s[j] /= weight;
            s[3] = (weight - 4) / 4;
            if (s[3] < 128) s[3] = s[3] * 5 / 4 > 128 ? 128 : s[3] * 5 / 4;      /* leaves and fences are cut by it: they must not vanish far away */
            const uint32_t key = s[0] >> 4 | s[1] >> 4 << 4 | s[2] >> 4 << 8 | (s[3] > 127 ? 7u : s[3] >> 5) << 12;
            if (!near[key]) {
                uint32_t best = ~0u;
                for (int i = 0; i < 256; i++) {
                    uint32_t d = 0;
                    for (int j = 0; j < 4; j++) { const int e = (int)(pal[i] >> 8 * j & 255) - (int)s[j]; d += e * e * (j == 3 ? 4 : 1); }
                    if (d < best) { best = d; near[key] = i + 1; }
                }
            }
            to[y * w + x] = (uint8_t)(near[key] - 1);
        }
    }
}

int main(void)
{
    enum { MOST = 256 * 256 * 2 };
    static uint8_t one[MOST], two[MOST];
    static uint32_t pal[256];
    double took[2] = {0, 0};
    uint32_t bad = 0;
    for (uint32_t k = 0; k < 240; k++) {
        const uint32_t w = 32u << any(4), h = 32u << any(4), kind = k % 6;
        uint32_t bytes;
        for (int i = 0; i < 256; i++) {                               /* all seen; two alphas; any alpha; few colours; greys, many as near; the lowest and highest numbers */
            const uint32_t rgb = kind == 4 ? any(32) * 8 * 0x10101 : kind == 5 ? any(8) * 0x1FE01FEu >> 1 & 0xFFFFFF : any(1 << 24);
            pal[i] = kind == 3 && i >= 16 ? 0 : rgb | (kind == 0 || kind == 3 ? 128 : kind == 1 ? any(2) * 128 : kind == 5 ? any(2) * 255 : any(256)) << 24;
        }
        ScarTexture t = {.w = (uint16_t)w, .h = (uint16_t)h, .pal = pal};
        t.levels = (uint8_t)sizes_of(w, h, &bytes);
        for (uint32_t i = 0; i < w * h; i++) one[i] = (uint8_t)(k % 4 == 1 ? any(256) : (i % w / 5 + i / w / 3 * 7 + any(3)) & (kind == 3 ? 15 : 255));
        memset(one + w * h, 0, bytes - w * h);
        memcpy(two, one, bytes);
        double at = hle_host_seconds();
        t.px = one; smaller_before(&t);
        took[0] += hle_host_seconds() - at; at = hle_host_seconds();
        t.px = two; scar_draw_smaller(&t);
        took[1] += hle_host_seconds() - at;
        if (memcmp(one, two, bytes) && !bad++) printf("FAILED: texture %u of %u x %u, kind %u\n", (unsigned)k, (unsigned)w, (unsigned)h, (unsigned)kind);
    }
    for (uint32_t w = 4; w <= 1024; w++)                              /* the division by a product: around every whole result */
        for (uint32_t q = 0; q <= 255; q++) for (int e = -1; e < 2; e++) {
            const uint32_t v = q * w + (uint32_t)e;
            if (v <= 255 * w && (uint32_t)((uint64_t)v * (((1u << 28) + w - 1) / w) >> 28) != v / w && !bad++) printf("FAILED: %u / %u\n", (unsigned)v, (unsigned)w);
        }
    printf("240 textures: %.0f ms the old way, %.0f ms now, here\n", took[0] * 1000, took[1] * 1000);
    puts(bad ? "test_sizes: FAILED" : "test_sizes: ok");
    return bad != 0;
}
