/* scar_draw_send reads a piece of the chain once. It used to read it twice, for the state and for the marks: here the old way, kept as it was, and pieces
   made up at random, right and broken ones. Both must leave the same bytes, state, marks and list.
   With SCENE: a made-up town drawn through scar_draw_mesh, its lists' digest printed (and how long it took), to compare two versions of scar_draw.c:
     gcc -std=gnu11 -O2 -DSCENE -DDRAW_C='"old/scar_draw.c"' -Itests/draw/fake -Isrc tests/draw/test_chain.c -lm */
#ifndef DRAW_C
#define DRAW_C "../../src/scar_draw.c"
#endif
#include DRAW_C
#include "../../src/scar_pool.c"
#include <time.h>
uint8_t hle_ram[HLE_RAM_SIZE], hle_spr[0x4000];
uint64_t hle_frame;
void hle_die(const char *f, ...) { puts(f); exit(1); }
double hle_host_seconds(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
uint32_t scar_gs_addr(int psm, uint32_t bp, uint32_t bw, int x, int y) { return psm == 0 ? bp * 64 + (uint32_t)(y * (int)bw * 64 + x) : (uint32_t)(y * (int)bw * 64 + x); }
static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void put64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }
static uint32_t seed = 1;
static uint32_t any(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }

/* what a material sends: registers, matrices, sometimes a mark, a FINISH, or something wrong. broken: one in so many */
static uint32_t piece(uint8_t *p, uint32_t room, uint32_t broken)
{
    static const uint8_t regs[] = {0x42, 0x47, 0x40, 0x4C, 0x4E, 0x43, 1, 6, 0x14, 0x3F};
    uint32_t n = 0;
    for (uint32_t tags = 1 + any(3); tags && n + 600 < room; tags--) {
        if (!any(3)) { memset(p + n, 0, 16); put32(p + n, 0x30000010); put32(p + n + 4, 0x500000); n += 16; }
        const uint32_t at = n;
        uint32_t q = at + 8;
        for (uint32_t cmds = 1 + any(6); cmds; cmds--) {
            const uint32_t what = any(12);
            if (q + 170 > at + 580) break;
            if (what == 0) { put32(p + q, 0x07000000u | any(0x420) | (any(2) ? 0x80000000u : 0)); q += 4; }
            else if (what == 1) { put32(p + q, any(2) ? 0x80000000u : 0x11000000u); q += 4; }
            else if (what == 2) { put32(p + q, 0x20000000); put32(p + q + 4, any(65536)); q += 8; }
            else if (what == 3) { const uint32_t b = any(20) * 4; put32(p + q, 0x6C040000u | (0x380 + b)); q += 4; for (int i = 0; i < 16; i++, q += 4) put32(p + q, any(1 << 24)); }
            else if (what == 4) { put32(p + q, 0x6C020013); q += 4; for (int i = 0; i < 8; i++, q += 4) put32(p + q, any(1 << 24)); }
            else {
                const uint32_t k = 1 + any(8);
                while ((q & 15) != 12) { put32(p + q, 0); q += 4; }
                put32(p + q, what == 5 ? 0x6C000000u | k << 16 | any(64) : (what & 1 ? 0x50000000u : 0x51000000u) | k); q += 4;
                for (uint32_t i = 0; i < k; i++, q += 16) {
                    const uint32_t r = any(40) ? regs[any(sizeof regs)] : 0x60 + any(3);
                    put64(p + q, r == 0x47 && !any(4) ? 0x38002 : r == 0x43 ? 0x26 : r == 0x4C ? (uint64_t)(any(3) ? 0 : 0xFFFFFF) << 32 | (any(4) ? 0 : 0x167) : (uint64_t)any(1 << 24) << 32 | any(1 << 24));
                    put64(p + q + 8, r);
                }
            }
        }
        while (q & 15) { put32(p + q, 0); q += 4; }
        put32(p + at, 0x10000000u | (q - at - 16) / 16); put32(p + at + 4, 0);
        n = q;
    }
    if (broken && !any(broken)) { for (uint32_t k = 1 + any(3); k; k--) put32(p + 4 * any(n / 4), seed); if (any(2)) n -= 4 * any(n / 4); }
    return n;
}

#ifndef SCENE
/* a draw's own part of the chain: GIF packets with the GS registers of its material, and the matrices of its bones */
static void state_before(const uint8_t *p, uint32_t n)
{
    for (uint32_t o = 0; o + 16 <= n;) {
        const uint32_t tag = rd32(p + o);
        if ((tag >> 28 & 7) != 1) { o += 16; continue; }              /* a reference: a texture or a mesh */
        uint32_t end = o + 16 + (tag & 0xFFFF) * 16, q = o + 8;
        if (end > n) end = n;
        while (q + 4 <= end) {
            const uint32_t w = rd32(p + q), cmd = w >> 24 & 0x7F, imm = w & 0xFFFF, num = w >> 16 & 255 ? w >> 16 & 255 : 256;
            uint32_t size = 0;
            q += 4;
            if (cmd >= 0x60) size = (((cmd & 3) == 3 ? 2 * num : ((cmd >> 2 & 3) + 1) * (32u >> (cmd & 3)) * num / 8) + 3) & ~3u;
            else if (cmd == 0x50 || cmd == 0x51) size = 16 * (imm ? imm : 65536);
            else if (cmd == 0x20) size = 4;
            else if (cmd == 0x30 || cmd == 0x31) size = 16;
            else if (cmd == 0x4A) size = 8 * num;
            if (size > end - q) break;
            const int fixed = cmd == 0x6C && !(imm & 0x8000);         /* VU1's own copy of a packet it sends itself, or matrices */
            if (cmd == 0x50 || cmd == 0x51 || (fixed && num <= 16)) {
                for (uint32_t a = q; a + 16 <= q + size; a += 16) {
                    const uint64_t v = rd64(p + a), reg = rd64(p + a + 8);
                    if (reg == 0x4C && fixed && (v >> 32 & 0xFFFFFF) == 0xFFFFFF) break;      /* from here on a pass that only writes alpha: not the state of the picture */
                    if (reg == 0x42) r_alpha = v;
                    else if (reg == 0x47) { r_test = v; if (v == 0x38002 && !fixed) { wiped = 1; wiped_in = 0; if (items) hud_on = 1; } }      /* only its sheets that clear the depth are drawn with this */
                    else if (reg == 0x40 && !fixed) r_scissor = v;
                    else if (reg == 0x4C && !fixed) r_frame = v;       /* (a second pass's in VU1's copy) */
                    else if (reg == 0x4E) r_zbuf = v;
                    else if (reg == 0x43 && !fixed) shine_next = (v & 255) == 0x26;        /* shine = this colour - the shadows: it becomes the picture's alpha */
                    else if (reg == 1 && shine_next && !fixed) { shine_next = 0; shine = v & 255; shine_starts(); }
                }
            }
            if (cmd == 0x6C && imm == 0x13) { memcpy(r_colour, p + q, 12); r_clear = 1; if (num > 1 && num < 7) memcpy(&r_clear, p + q + 20, 4); }
            if (fixed && (imm & 0x3FF) >= 0x380 && (imm & 0x3FF) + num <= 0x400)
                memcpy(vu_bones[(imm & 0x3FF) - 0x380], p + q, 16 * num);
            q += size;
        }
        o = end;
    }
}

/* the marks and the GS's FINISH, once a frame, are waited for */
static uint32_t send_before(uint8_t *p, uint32_t n, int is_loose)
{
    uint32_t mark[64], marks = 0, other = 0;
    if (is_loose) scar_draw_loose(p, n);
    else state_before(p, n);
    st.sends++;
    for (uint32_t o = 0; scar_draw_skip && o + 16 <= n && !other;) {
        const uint32_t tag = rd32(p + o), id = tag >> 28 & 7;
        if (id == 3 && !(tag >> 31)) { o += 16; continue; }
        if (id != 1 || tag >> 31) { other = 1; break; }
        uint32_t q = o + 8;
        const uint32_t end = o + 16 + (tag & 0xFFFF) * 16;
        if (end > n) { other = 1; break; }
        while (q + 4 <= end) {
            const uint32_t w = rd32(p + q), cmd = w >> 24 & 0x7F, imm = w & 0xFFFF, num = w >> 16 & 255 ? w >> 16 & 255 : 256;
            uint32_t size = 0;
            q += 4;
            if (cmd >= 0x60) size = (((cmd & 3) == 3 ? 2 * num : ((cmd >> 2 & 3) + 1) * (32u >> (cmd & 3)) * num / 8) + 3) & ~3u;
            else if (cmd == 0x50 || cmd == 0x51) size = 16 * (imm ? imm : 65536);
            else if (cmd == 0x20) size = 4;
            else if (cmd == 0x30 || cmd == 0x31) size = 16;
            else if (cmd == 0x4A) size = 8 * num;
            if (size > end - q || cmd == 6) { other = 1; break; }       /* cut by the tag's end, or PATH3 masked: sent as it is */
            if (scar_draw_marks && cmd == 7) last_mark = imm;
            if (scar_draw_marks && w >> 31) mark_done();
            else if (!scar_draw_marks && (cmd == 7 || w >> 31)) { if (marks == 60) { other = 1; break; } mark[marks++] = cmd == 7 ? w : w & 0x80000000u; }
            if (cmd == 0x50 || cmd == 0x51)
                for (uint32_t a = q; a + 16 <= q + size; a += 16) { const uint64_t reg = rd64(p + a + 8); if (reg >= 0x60 && reg <= 0x62) other = 1; }
            q += size;
        }
        o = end;
    }
    if (scar_draw_skip && !other) {
        if (!marks) { n = 0; st.unsent++; }
        else {                                                        /* one tag; its own two words and whole quadwords of marks */
            while ((marks & 3) != 2) mark[marks++] = 0;
            const uint32_t tag[2] = {0x10000000u | (marks - 2) / 4, 0};
            memcpy(p, tag, 8);
            memcpy(p + 8, mark, 4 * marks);
            n = 8 + 4 * marks;
        }
    }
    return n;
}


/* everything the reading of the chain may change */
typedef struct { uint64_t reg[5]; float colour[3], clear, bones[128][4]; uint32_t mark, next, on, wiped, hud, shine, items; uint64_t marks, unsent, sends; uint8_t table[0x1000]; } All;
static void take(All *a)
{
    memset(a, 0, sizeof *a);
    a->reg[0] = r_alpha; a->reg[1] = r_test; a->reg[2] = r_scissor; a->reg[3] = r_frame; a->reg[4] = r_zbuf;
    memcpy(a->colour, r_colour, 12); a->clear = r_clear; memcpy(a->bones, vu_bones, sizeof vu_bones);
    a->mark = last_mark; a->next = shine_next; a->on = shine_on; a->wiped = wiped; a->hud = hud_on; a->shine = shine; a->items = items;
    a->marks = n_marks; a->unsent = st.unsent; a->sends = st.sends;
    memcpy(a->table, hle_ram + SENDS_WAITING, sizeof a->table);
}
static void give(const All *a)
{
    r_alpha = a->reg[0]; r_test = a->reg[1]; r_scissor = a->reg[2]; r_frame = a->reg[3]; r_zbuf = a->reg[4];
    memcpy(r_colour, a->colour, 12); r_clear = a->clear; memcpy(vu_bones, a->bones, sizeof vu_bones);
    last_mark = a->mark; shine_next = a->next; shine_on = a->on; wiped = a->wiped; hud_on = a->hud; shine = a->shine; items = a->items;
    n_marks = a->marks; st.unsent = a->unsent; st.sends = a->sends;
    memcpy(hle_ram + SENDS_WAITING, a->table, sizeof a->table);
}
int main(void)
{
    static uint8_t p[4096 + 65536], a[sizeof p], b[sizeof p];
    static All first, one, two;
    uint32_t bad = 0, whole = 0, less = 0, none = 0;
    scar_draw_on = 1; scar_draw_hud = 0;
    for (uint32_t k = 0; k < 400000; k++) {
        const uint32_t n = piece(p, 2048, 3);
        scar_draw_skip = any(8) != 0; scar_draw_marks = any(3) != 0;
        const int is_loose = !any(5);
        for (int i = 0; i < 16; i++) put32(hle_ram + SENDS_WAITING + 4 * any(0x400), 7);
        memcpy(a, p, 4096); memcpy(b, p, 4096);
        take(&first);
        const uint32_t x = send_before(a, n, is_loose);
        take(&one);
        give(&first);
        const uint32_t y = scar_draw_send(b, n, is_loose);
        take(&two);
        if (x != y || memcmp(a, b, 4096) || memcmp(&one, &two, sizeof one)) { if (!bad++) printf("FAILED: piece %u of %u bytes: %u bytes left, were %u\n", (unsigned)k, (unsigned)n, (unsigned)y, (unsigned)x); }
        if (y == n) whole++; else if (y) less++; else none++;
        if (k % 64 == 63) scar_draw_frame();
    }
    printf("pieces: %u sent whole, %u only their marks, %u not at all; %u read otherwise than before\n", (unsigned)whole, (unsigned)less, (unsigned)none, (unsigned)bad);
    if (!whole || !less || !none) bad = 1;
    puts(bad ? "test_chain: FAILED" : "test_chain: ok");
    return bad != 0;
}
#else
enum { PLACES = 700, STEP = 0x6000, FROM = 0x400000, CTX = 0x200000, CONST = 0x220000, BUFFERS = 0x230000 };
static void place(uint32_t k, uint32_t s0)                            /* a material, its texture with a palette, and a mesh */
{
    const uint32_t s = FROM + k * STEP;
    uint8_t *const r = hle_ram + s;
    const uint32_t n = 40 + k % 60;
    memset(r, 0, STEP);
    put32(r, k % 5 ? 0x7FD3B0 : 0x801B60); put32(r + 16, s + 0x100); put32(r + 24, s + 0x300);
    const uint64_t tex0 = 0x100 | 2ull << 14 | 0x13ull << 20 | 7ull << 26 | 7ull << 30 | (uint64_t)(0x100 + 64) << 37;
    put32(r + 0x100, 0x7FDEE0); put32(r + 0x10C, s0); put32(r + 0x120, s + 0x400); put64(r + 0x128, tex0); put32(r + 0x190, s + 0x200);
    uint8_t *a = r + 0x200;
    for (int i = 0; i < 2; i++) {
        const uint64_t w = i ? 16 : 128, form = i ? 0 : 0x13;
        put32(a, 0x10000003); a += 16;
        put64(a, (0x100ull + (i ? 64 : 0)) << 32 | (uint64_t)(i ? 1 : 2) << 48 | form << 56); put64(a + 8, 0x50);
        put64(a + 16, 0); put64(a + 24, 0x51); put64(a + 32, w | w << 32); put64(a + 40, 0x52); a += 48;
        put32(a, 0x30000000 | (i ? 64 : 1024)); put32(a + 4, i ? s + 0x400 : s + 0x800); a += 16;
    }
    put32(a, 0x70000000);
    for (uint32_t i = 0; i < 256; i++) put32(r + 0x400 + 4 * i, s0 * 0x10101 + i);
    memset(r + 0x800, (int)(s0 & 255), 128 * 128);
    a = r + 0x4800;
    put32(a, 0x6C048000); put32(a + 4, n); { const float f[8] = {0, 0, 0, 1, 1.0f / 256, 1, 1, 1}; memcpy(a + 20, f, 32); } put64(a + 52, 4ull << 47); a += 68;
    put32(a, 0x69008001 | n << 16); a += 4;
    for (uint32_t i = 0; i < n; i++, a += 6) { const int16_t v[3] = {(int16_t)i, (int16_t)(i & 1), (int16_t)s0}; memcpy(a, v, 6); }
    a = r + 0x4800 + ((a - r - 0x4800 + 3) & ~3u);
    uint8_t *const b = hle_ram + BUFFERS + 64 * k;
    put32(b + 24, s + 0x4800); put32(b + 28, (uint32_t)(a - r - 0x4800));
}
static uint64_t digest = 14695981039346656037ull;
static void add(const void *p, size_t n) { const uint8_t *b = p; while (n--) digest = (digest ^ *b++) * 1099511628211ull; }
int main(int argc, char **argv)
{
    const uint32_t frames = argc > 1 ? (uint32_t)atoi(argv[1]) : 600;
    static uint8_t chain[64][4096], sent[4096];
    static uint32_t bytes[64];
    double took = 0;
    uint64_t draws = 0;
    scar_draw_on = 1; scar_draw_hud = 0;
    for (uint32_t k = 0; k < PLACES; k++) place(k, k + 1);
    for (int i = 0; i < 64; i++) bytes[i] = piece(chain[i], 700, 0);
    put32(hle_ram + CTX + 928, CONST);
    for (int i = 0; i < 0x1E0; i += 4) { const float f = (float)(i % 28) * 0.25f + 1; memcpy(hle_ram + CONST + i, &f, 4); }
    for (uint32_t f = 0; f < frames; f++) {
        const uint32_t at = f / 2 % (PLACES - 400);
        if (f % 7 == 3) place(at + 200, f + 5000);                    /* the game loads something else there */
        if (f % 5 == 1) { hle_ram[FROM + (at + 100) * STEP + 0x4800 + 72 + 6 * (f % 30)] ^= 1; hle_ram[FROM + (at + 90) * STEP + 0x400 + f % 1024] ^= 4; hle_ram[FROM + (at + 80) * STEP + 40 + f % 60] ^= 1; }
        for (int i = 0; i < 16; i++) { const float x = (float)((f * 7 + (uint32_t)i * 13) % 100) * 0.1f; memcpy(hle_ram + CTX + 0x10 + 4 * i, &x, 4); }
        const double t = hle_host_seconds();
        for (uint32_t k = 0; k < 1200; k++) {                         /* as the hooks of scar_p3d.c do */
            const uint32_t j = at + k % 400, s = FROM + j * STEP;
            if (!scar_draw_known(3, CTX, s)) { const uint32_t c = (j + f) % 64; memcpy(sent, chain[c], bytes[c]); scar_draw_send(sent, bytes[c], 0); r_frame = 0; }
            scar_draw_mesh(3, CTX, s, BUFFERS + 64 * j);
        }
        took += hle_host_seconds() - t;
        draws += items;
        for (uint32_t k = 0; k < items; k++) {                        /* (no addresses: they are another run's) */
            ScarItem i = now->item[k];
            const ScarMesh *m = i.mesh;
            const ScarTexture *x = i.tex;
            if (i.clip) add(i.clip, 64);
            i.mesh = NULL; i.tex = NULL; i.clip = NULL;
            add(&i, sizeof i);
            if (m && f % 8 == 0) { add(&m->addr, 4); add(&m->vn, 8); add(m->v, m->vn * sizeof *m->v); add(m->i, m->in * 2); add(m->bounds, 24); }
            if (x) { add(&x->addr, 4); add(x->pal, 1024); if (f % 50 == 0) add(x->px, (size_t)x->w * x->h); }
        }
        scar_draw_frame();
    }
    printf("scene: %llu draws, %llu known, %llu sent, %llu meshes made (%llu again), %llu textures; digest %016llx\n", (unsigned long long)draws, (unsigned long long)st.known,
           (unsigned long long)st.sends, (unsigned long long)st.made, (unsigned long long)st.made_again, (unsigned long long)st.made_tex, (unsigned long long)digest);
    printf("%.3f ms a frame here\n", took * 1000 / frames);
    return 0;
}
#endif
