/* room_view.c - draws room.bin files (make_room.py's format, the *-scene.bin of a shot) as the Vita's shaders do, in a fraction of a second each.
 *
 *     room_view OUT.png COLUMNS DIVISOR scene.bin [scene.bin ..] [-only A-B | -but A-B] [-at X,Y]
 *
 * A sheet of pictures of 960 x 544 / DIVISOR. -only, -but: a range of draws, to find out which one a thing on the picture is. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define W 960
#define H 544
typedef struct { uint32_t v0, vn, i0, in, tex, state; float limit, fix, scale, uv, origin[3]; uint32_t lines; float world[4][4]; } Row;
typedef struct { uint16_t w, h; uint32_t px, pal; } Tex;
typedef struct { int16_t p[4], uv[2]; uint8_t c[4]; } Vertex;
typedef struct { float x, y, w, a[8]; } Point;                        /* a: r g b a (1 = 128), u v; the paint of cars: u v of the texture whose alpha it goes by */
static float pic[H][W][4], depth[H][W];
static float least;                     /* what the PS2 puts where the alpha is 0 or full before the shadows are laid on: the sheet's fix */
static int sheeted;                     /* -1: before the sheet of shadows, in a picture that has one */
static int8_t count[H][W];             /* faces of volumes of shadow behind what is there */
static uint32_t flare[16][2];          /* points of the sun's squares: whole, seen */
static float sky[128][128][4];         /* what the sea mirrors: drawn first, by rows with bit 24, in the upper left corner */
static float surf[H][W];               /* how much surf the strips along a beach ask for */
static uint32_t sea_from;              /* the first row of the sea */
static int at_x = -1, at_y, now_k;     /* -at X,Y: which draws change that point, and how */

static uint8_t *load(const char *path, long *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); *n = ftell(f); rewind(f);
    uint8_t *b = malloc(*n + 16);
    if (fread(b, 1, *n, f) != (size_t)*n) *n = 0;
    fclose(f);
    return b;
}
static int kept(int x, int n, int held) { return held ? x < 0 ? 0 : x >= n ? n - 1 : x : (x % n + n) % n; }      /* held: the texture does not repeat */
static void texel(const Tex *t, const uint8_t *px, float u, float v, uint32_t held, float o[4])
{
    const float x = u * t->w - 0.5f, y = v * t->h - 0.5f;
    const int x0 = (int)floorf(x), y0 = (int)floorf(y);
    const float fx = x - x0, fy = y - y0;
    for (int j = 0; j < 4; j++) o[j] = 0;
    for (int k = 0; k < 4; k++) {
        const int a = kept(x0 + (k & 1), t->w, held & 1), b = kept(y0 + (k >> 1), t->h, held & 2);
        const uint8_t *c = px + t->pal + 4 * px[t->px + b * t->w + a];
        const float g = (k & 1 ? fx : 1 - fx) * (k >> 1 ? fy : 1 - fy);
        for (int j = 0; j < 4; j++) o[j] += g * c[j];
    }
}
static void sky_texel(float u, float v, float o[4])
{
    const float x = u * 128 - 0.5f, y = v * 128 - 0.5f;
    const int x0 = (int)floorf(x), y0 = (int)floorf(y);
    const float fx = x - x0, fy = y - y0;
    for (int j = 0; j < 4; j++) o[j] = 0;
    for (int k = 0; k < 4; k++) for (int j = 0; j < 3; j++) o[j] += (k & 1 ? fx : 1 - fx) * (k >> 1 ? fy : 1 - fy) * sky[(y0 + (k >> 1)) & 127][(x0 + (k & 1)) & 127][j];
    o[3] = 128;
}
static void sky_done(void)                                            /* keeps the corner, and clears the picture for the real one */
{
    for (int y = 0; y < 128; y++) for (int x = 0; x < 128; x++) memcpy(sky[y][x], pic[(int)((y + 0.5f) * H / 448)][(int)(120 + (x + 0.5f) * 1.125f)], sizeof sky[y][x]);
    memset(pic, 0, sizeof pic); memset(depth, 0, sizeof depth);
}
static void triangle(const Point *p, const Row *d, const Tex *t, const Tex *own_t, const uint8_t *px)
{
    float sx[3], sy[3];
    for (int k = 0; k < 3; k++) { sx[k] = W / 2 + W / 2 * 0.75f * p[k].x / p[k].w; sy[k] = H / 2 - H / 2 * p[k].y / p[k].w; }
    const float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
    if (!(fabsf(area) > 1e-9f)) return;
    /* which points are inside: with whole numbers (1/256 of a point), as a GPU does, or faces that share an edge leave points between them: shadows are counted by it */
    int64_t ex[3], ey[3];
    for (int k = 0; k < 3; k++) { ex[k] = llrint(sx[k] * 256.0); ey[k] = llrint(sy[k] * 256.0); }
    const __int128 turn = (__int128)(ex[1] - ex[0]) * (ey[2] - ey[0]) - (__int128)(ex[2] - ex[0]) * (ey[1] - ey[0]);
    if (!turn) return;
    float lo = fminf(sy[0], fminf(sy[1], sy[2])), hi = fmaxf(sy[0], fmaxf(sy[1], sy[2])), le = fminf(sx[0], fminf(sx[1], sx[2])), ri = fmaxf(sx[0], fmaxf(sx[1], sx[2]));
    if (lo >= H || hi <= 0 || le >= W || ri <= 0) return;
    int y0 = lo < 0 ? 0 : (int)lo, y1 = hi >= H ? H - 1 : (int)hi, x0 = le < 0 ? 0 : (int)le, x1 = ri >= W ? W - 1 : (int)ri;
    if (d->state & 128) {                                             /* a scissor, in a picture of 640 x 448: columns + 128 in the state, lines apart */
        const float a = ((int)(d->state >> 8 & 0x3FF) - 128) * 1.125f + 120, b = ((int)(d->state >> 20) - 127) * 1.125f + 120;
        const float e = (d->lines & 0xFFFF) * H / 448.0f, f = ((d->lines >> 16) + 1) * H / 448.0f;
        if (x0 < (int)(a + 0.5f)) x0 = (int)(a + 0.5f);
        if (x1 > (int)(b + 0.5f) - 1) x1 = (int)(b + 0.5f) - 1;
        if (y0 < (int)(e + 0.5f)) y0 = (int)(e + 0.5f);
        if (y1 > (int)(f + 0.5f) - 1) y1 = (int)(f + 0.5f) - 1;
    }
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
        const float X = x + 0.5f, Y = y + 0.5f;
        float g[3];
        g[0] = ((sx[1] - X) * (sy[2] - Y) - (sx[2] - X) * (sy[1] - Y)) / area;
        g[1] = ((sx[2] - X) * (sy[0] - Y) - (sx[0] - X) * (sy[2] - Y)) / area;
        g[2] = 1 - g[0] - g[1];
        int out = 0;
        for (int k = 0; k < 3 && !out; k++) {
            const int from = turn > 0 ? (k + 1) % 3 : (k + 2) % 3, to = turn > 0 ? (k + 2) % 3 : (k + 1) % 3;
            const int64_t dx = ex[to] - ex[from], dy = ey[to] - ey[from];
            const __int128 side = (__int128)dx * (256 * y + 128 - ey[from]) - (__int128)dy * (256 * x + 128 - ex[from]);
            out = side < 0 || (!side && !(dy < 0 || (!dy && dx > 0)));                 /* on the edge: only one of the two faces has it */
        }
        if (out) continue;
        const float z = g[0] / p[0].w + g[1] / p[1].w + g[2] / p[2].w;
        const int shadow = (d->state & 15) == 7 ? 1 : (d->state & 15) == 8 ? 2 : 0;
        if (shadow == 1) { if (z < depth[y][x] * 0.999999f) count[y][x] += area > 0 ? 1 : -1; continue; }
        if (shadow == 2) { float *s = pic[y][x]; if (count[y][x]) { for (int j = 0; j < 3; j++) s[j] *= 1 - (d->limit > 0 ? d->limit : s[3]); if (d->limit > 0) count[y][x] = 0; else s[3] = 0; } continue; }      /* limit: in rooms */
        if (count[y][x] && ((d->state & 15) == 6 || ((d->state >> 18 & 3) == 2 && (d->state & 192) == 64))) continue;      /* no other shadow and no shine over a shadow */
        const int seen = d->state & 64 || (!(d->state & 128) && d->state >> 22 & 1 ? z > depth[y][x] * 1.000001f : z >= depth[y][x] * 0.999999f);      /* 22: not at the same depth */
        if (x == at_x && y == at_y) printf("%d: %.4g away, there %.4g%s", now_k, 1 / z, depth[y][x] > 0 ? 1 / depth[y][x] : INFINITY, seen ? "; " : ": hidden\n");
        if (!seen) continue;
        float a[8], c[4];
        for (int j = 0; j < 8; j++) a[j] = (g[0] * p[0].a[j] / p[0].w + g[1] * p[1].a[j] / p[1].w + g[2] * p[2].a[j] / p[2].w) / z;
        if (!(d->state & 128) && d->state >> 25 & 1) sky_texel(a[4], a[5], c); else texel(t, px, a[4], a[5], d->tex >> 30, c);
        for (int j = 0; j < 3; j++) { c[j] *= a[j]; if (c[j] > 255) c[j] = 255; }
        const float own = c[3];                                       /* lit ones that do not blend: the vertices' alpha is not of this picture, but for shadows */
        c[3] *= a[3];
        if ((d->state & 16) && (!(d->state & 128) && d->state >> 20 & 1 ? own : c[3]) < d->limit) { if (x == at_x && y == at_y) printf("cut\n"); continue; }
        float s = c[3] / 128;
        if (s > 1) s = 1;
        float *q = pic[y][x], by = 0;
        if (own_t) { float o[4]; texel(own_t, px, a[6], a[7], 0, o); by = o[3] / 128; }
        const float there = q[3];
        const int full = !(d->state & 128) && d->state >> 23 & 1;     /* ScarItem.full */
        const int mask = d->state >> 18 & 3;                          /* 0 colour and alpha, 1 colour, 2 alpha, 3 nothing */
        if (mask == 2 && (d->state & 207) == 65) { if ((uint32_t)now_k < sea_from) surf[y][x] = s; continue; }      /* the surf's strips: is_surf in scar_draw_gxm.c */
        if (mask == 3) { const int f = d->state & 128 ? 0 : d->state >> 8 & 3; if (f == 1 || f == 2) flare[d->state >> 10 & 15][f - 1]++; continue; }
        for (int j = 0; j < 3 && mask != 2; j++) {
            switch (d->state & 15) {
            case 0: q[j] = c[j]; break;
            case 1: q[j] = c[j] * s + q[j] * (1 - s); break;
            case 2: q[j] += c[j] * d->fix; break;
            case 3: q[j] -= c[j] * s; break;
            case 5: q[j] += c[j] * d->fix * there; break;
            case 6: q[j] *= 1 - s * d->fix; break;
            case 9: q[j] += c[j] * by; break;
            case 10: q[j] += c[j] * (c[3] < 255 ? c[3] / 128 : 255 / 128.0f) + c[j] * surf[y][x]; break;
            default: q[j] -= c[j] * d->fix;
            }
            q[j] = q[j] < 0 ? 0 : q[j] > 255 ? 255 : q[j];
        }
        if ((d->state & 15) == 6) q[3] = fmaxf(there - s * d->fix, 0);
        else if (mask != 1) q[3] = (d->state & 143) == 10 ? least : sheeted >= 0 || mask == 2 || (d->state & 15) > 1 ? s : d->state & 15 ? there * (1 - (full ? there : s)) : full || s < 0.0076f || s >= 0.998f ? least : s;
        if (x == at_x && y == at_y) printf("state %x, colour of the vertices x 128 %.0f %.0f %.0f %.0f, texel x %.0f %.0f %.0f %.0f -> %.0f %.0f %.0f alpha %.2f\n", d->state & 127, a[0] * 128, a[1] * 128, a[2] * 128, a[3] * 128, c[0], c[1], c[2], c[3], q[0], q[1], q[2], q[3]);
        if (!(d->state & 32)) depth[y][x] = z;
    }
}
static void between(Point *o, const Point *a, const Point *b)
{
    const float g = (0.05f - a->w) / (b->w - a->w), *x = &a->x, *y = &b->x;
    for (int j = 0; j < 11; j++) (&o->x)[j] = x[j] + (y[j] - x[j]) * g;
}
/* the blind rage (state 11), as fs_rage: tone, glow, slope, dark, fall */
static void rage(const float *r)
{
    static float was[H][W][4];
    memcpy(was, pic, sizeof was);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        float soft[3] = {0, 0, 0};
        for (int e = 0; e < 4; e++) {                                 /* four looks between the points around, 1.1 away */
            const int far = e & 1 ? 1 : -1;
            for (int k = 0; k < 2; k++) {
                int u = e < 2 ? x + far * (1 + k) : x, v = e < 2 ? y : y + far * (1 + k);
                u = u < 0 ? 0 : u >= W ? W - 1 : u; v = v < 0 ? 0 : v >= H ? H - 1 : v;
                for (int j = 0; j < 3; j++) soft[j] += was[v][u][j] * (k ? 0.1f : 0.9f) / (4 * 255);
            }
        }
        const float l = 0.256f * soft[0] + 0.642f * soft[1] + 0.131f * soft[2] - 0.0129f, a = 0.69f * soft[0] + 0.03f * soft[1] + 0.36f * soft[2] - 0.0294f;
        const float g = a + (was[y][x][1] / 255 - a) * (75 / 128.0f), dark = fmaxf(r[7] - r[8] * g, 0);
        for (int j = 0; j < 3; j++) pic[y][x][j] = fminf(fmaxf((fminf(fmaxf(r[j] + r[4 + j] * l + soft[j] * r[3], 0), 1) - dark) * (255 / 128.0f), 0), 1) * 255;
        depth[y][x] = 0;
        count[y][x] = 0;
    }
}
static void scene(const uint8_t *b, uint32_t from, uint32_t to, int but)
{
    uint32_t h[12];
    memset(pic, 0, sizeof pic); memset(depth, 0, sizeof depth); memset(flare, 0, sizeof flare); memset(count, 0, sizeof count);
    memcpy(h, b, 48);
    const uint8_t *px = b + h[10];
    sheeted = 0;
    sea_from = 0;
    memset(surf, 0, sizeof surf);
    for (uint32_t k = 0; k < h[3] && !sea_from; k++) if ((((const Row *)(b + h[7]))[k].state & 0x2000080) == 0x2000000) sea_from = k;
    uint32_t last = 0;                                                /* the last sheet: a room has one, its people another */
    for (uint32_t k = 0; k < h[3]; k++) if ((((const Row *)(b + h[7]))[k].state & 143) == 8) { sheeted = -1; last = k; least = ((const Row *)(b + h[7]))[k].fix > 0 ? ((const Row *)(b + h[7]))[k].fix : 20 / 128.0f; }
    for (uint32_t k = 0; k < h[3]; k++) {
        if ((k >= from && k <= to) == but) continue;
        now_k = (int)k;
        if (k == last && (((const Row *)(b + h[7]))[k].state & 143) == 8) sheeted = 1;
        const uint32_t before = k ? ((const Row *)(b + h[7]))[k - 1].state : 0, here = ((const Row *)(b + h[7]))[k].state;
        if ((here & 143) == 7 && (before & 143) != 7) memset(count, 0, sizeof count);      /* each sheet has its own shadows */
        if (!(before & 128) && before >> 24 & 1 && (here & 128 || !(here >> 24 & 1))) sky_done();
        Row own = ((const Row *)(b + h[7]))[k];
        const Row *d = &own;
        if (!(own.state & 128) && (own.state & 15) == 11) { rage(own.world[0]); continue; }
        if (!(own.state & 128) && (own.state >> 8 & 3) == 3) { const uint32_t *f = flare[own.state >> 10 & 15]; own.fix *= f[0] ? (float)f[1] / f[0] : 0; }
        const Tex *t = (const Tex *)(b + h[6]) + (d->tex & 0x3FFFFFFF);
        const Vertex *v = (const Vertex *)(b + h[8]) + d->v0;
        const uint16_t *i = (const uint16_t *)(b + h[9]) + d->i0;
        const Row *base = !(d->state & 128) && (d->state & 15) == 9 ? (const Row *)(b + h[7]) + d->lines : NULL;
        const Vertex *base_v = base ? (const Vertex *)(b + h[8]) + base->v0 : NULL;
        const Tex *base_t = base ? (const Tex *)(b + h[6]) + (base->tex & 0x3FFFFFFF) : NULL;
        Point *p = malloc((d->vn + 1) * sizeof *p);
        for (uint32_t q = 0; q < d->vn; q++) {
            const float x[4] = {v[q].p[0] * d->scale + d->origin[0], v[q].p[1] * d->scale + d->origin[1], v[q].p[2] * d->scale + d->origin[2], 1};
            float o[3] = {0, 0, 0};
            for (int e = 0; e < 4; e++) for (int j = 0; j < 3; j++) o[j] += x[e] * d->world[e][j];
            p[q].x = o[0]; p[q].y = o[1]; p[q].w = o[2];
            for (int j = 0; j < 4; j++) p[q].a[j] = v[q].c[j] / 128.0f;
            for (int j = 0; j < 2; j++) p[q].a[4 + j] = v[q].uv[j] * d->uv;
            for (int j = 0; j < 2; j++) p[q].a[6 + j] = base ? base_v[q].uv[j] * base->uv : 0;
        }
        for (uint32_t q = 0; q + 2 < d->in; q += 3) {
            const Point *a[3] = {p + i[q], p + i[q + 1], p + i[q + 2]};
            Point o[4];
            int n = 0;
            for (int e = 0; e < 3; e++) {
                const Point *r = a[e], *s = a[(e + 1) % 3];
                if (r->w >= 0.05f) o[n++] = *r;
                if ((r->w >= 0.05f) != (s->w >= 0.05f)) between(&o[n++], r->w < s->w ? r : s, r->w < s->w ? s : r);      /* the same whichever face asks */
            }
            for (int e = 1; e + 1 < n; e++) { const Point f[3] = {o[0], o[e], o[e + 1]}; triangle(f, d, t, base_t, px); }
        }
        free(p);
    }
}
static uint32_t crc_of(uint32_t c, const uint8_t *p, size_t n)
{
    while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0); }
    return c;
}
static void put32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static void chunk(FILE *f, const char *name, const uint8_t *d, uint32_t n)
{
    uint8_t w[8];
    put32(w, n); memcpy(w + 4, name, 4); fwrite(w, 1, 8, f); fwrite(d, 1, n, f);
    put32(w, ~crc_of(crc_of(~0u, (const uint8_t *)name, 4), d, n)); fwrite(w, 1, 4, f);
}
int main(int argc, char **argv)
{
    if (argc < 5) { fputs("room_view OUT.png COLUMNS DIVISOR scene.bin .. [-only A-B | -but A-B]\n", stderr); return 1; }
    uint32_t from = 0, to = ~0u;
    int but = 0, n = 0;
    const char *file[256];
    for (int k = 4; k < argc && n < 256; k++) {
        if (!strcmp(argv[k], "-at") && k + 1 < argc) { sscanf(argv[++k], "%d,%d", &at_x, &at_y); continue; }
        if ((!strcmp(argv[k], "-only") || !strcmp(argv[k], "-but")) && k + 1 < argc) { but = argv[k][1] == 'b'; if (sscanf(argv[++k], "%u-%u", &from, &to) < 2) to = from; }
        else file[n++] = argv[k];
    }
    const int cols = atoi(argv[2]), div = atoi(argv[3]), w = W / div, h = H / div, lines = (n + cols - 1) / cols * h, wide = cols * w * 3 + 1;
    uint8_t *sheet = calloc(lines, wide);
    for (int k = 0; k < n; k++) {
        long size = 0;
        uint8_t *b = load(file[k], &size);
        if (!b || size < 128 || memcmp(b, "ROOM", 4)) { fprintf(stderr, "cannot read %s\n", file[k]); free(b); continue; }
        scene(b, from, to, but);
        free(b);
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) for (int j = 0; j < 3; j++) {
            float s = 0;
            for (int q = 0; q < div * div; q++) s += pic[y * div + q / div][x * div + q % div][j];
            sheet[(size_t)(k / cols * h + y) * wide + 1 + (k % cols * w + x) * 3 + j] = (uint8_t)(s / (div * div) + 0.5f);
        }
    }
    const size_t raw = (size_t)lines * wide, blocks = (raw + 65534) / 65535;
    uint8_t *z = malloc(raw + 5 * blocks + 6), *o = z;
    uint32_t a = 1, b = 0;
    *o++ = 0x78; *o++ = 1;
    for (size_t at = 0; at < raw; at += 65535) {
        const uint32_t m = raw - at < 65535 ? (uint32_t)(raw - at) : 65535;
        *o++ = at + m == raw; *o++ = m; *o++ = m >> 8; *o++ = ~m; *o++ = ~m >> 8;
        memcpy(o, sheet + at, m); o += m;
    }
    for (size_t k = 0; k < raw; k++) { a = (a + sheet[k]) % 65521; b = (b + a) % 65521; }
    put32(o, b << 16 | a); o += 4;
    FILE *f = fopen(argv[1], "wb");
    if (!f) { fprintf(stderr, "cannot write %s\n", argv[1]); return 1; }
    uint8_t head[13] = {0};
    put32(head, cols * w); put32(head + 4, lines); head[8] = 8; head[9] = 2;
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    chunk(f, "IHDR", head, 13); chunk(f, "IDAT", z, (uint32_t)(o - z)); chunk(f, "IEND", NULL, 0);
    return fclose(f) != 0;
}