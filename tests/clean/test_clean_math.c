/*
 * Tests for clean_math.c. Prints the failures and a summary; exit code 0 if
 * everything passed. Build once as is and, on a NEON machine, once more with
 * CLEAN_MATH_PLAIN_C defined for both files.
 *
 * Written from the descriptions in docs/clean/, by an author who has not seen
 * the game's code or its converted form.
 *
 * On Linux every input is placed right before a page that cannot be read, so
 * reading past the end of an array crashes the test.
 */
#ifdef __linux__
#define _GNU_SOURCE
#include <sys/mman.h>
#include <unistd.h>
#endif

#include "clean_math.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;

#define CHECK(ok, ...)                                    \
    do {                                                  \
        checks++;                                         \
        if (!(ok) && ++failures <= 40) {                  \
            printf("FAIL %s:%d: ", __func__, __LINE__);   \
            printf(__VA_ARGS__);                          \
            printf("\n");                                 \
        }                                                 \
    } while (0)

#define COUNT(a) ((int)(sizeof(a) / sizeof *(a)))
#define U 0x1p-24

/* ---- memory whose end is guarded ---------------------------------------- */

#define SLOTS 16
#define SLOT_BYTES (256 * 1024) /* also the size of the block in test_boxes */

/* n bytes ending exactly at the guard. Slots are reused by number. */
static void *guarded(int slot, size_t bytes)
{
    static char *base[SLOTS];
    if (!base[slot]) {
#ifdef __linux__
        size_t page = (size_t)sysconf(_SC_PAGESIZE);
        char *m = mmap(NULL, SLOT_BYTES + page, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (m == MAP_FAILED || mprotect(m + SLOT_BYTES, page, PROT_NONE)) {
            perror("guard page");
            exit(2);
        }
        base[slot] = m;
#else
        base[slot] = malloc(SLOT_BYTES);
        if (!base[slot])
            exit(2);
#endif
    }
    return base[slot] + SLOT_BYTES - bytes;
}

static void *guarded_copy(int slot, const void *from, size_t bytes)
{
    return memcpy(guarded(slot, bytes), from, bytes);
}

/* ---- random numbers ------------------------------------------------------ */

static uint32_t state = 12345;

static uint32_t next(void)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

static int below(int n)
{
    return (int)(next() % (uint32_t)n);
}

static float uniform(float a, float b)
{
    return a + (b - a) * ((float)(next() >> 8) * 0x1p-24f);
}

static void random_matrix(float m[16], float size)
{
    for (int i = 0; i < 16; i++)
        m[i] = uniform(-size, size);
}

static void random_turn(float q[4])
{
    float s;
    do {
        s = 0;
        for (int i = 0; i < 4; i++) {
            q[i] = uniform(-1, 1);
            s += q[i] * q[i];
        }
    } while (s > 1 || s < 0.01f);
    s = 1 / sqrtf(s);
    for (int i = 0; i < 4; i++)
        q[i] *= s;
}

static void transposed(float out[16], const float m[16])
{
    for (int i = 0; i < 16; i++)
        out[i] = m[(i % 4) * 4 + i / 4];
}

/* ---- 01 ------------------------------------------------------------------ */

#define IDENTITY {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}
#define ONE_TO_16 {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}
#define TURN_Z {0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}
#define TURN_X {1, 0, 0, 0, 0, 0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1}
#define MOVE_X5 {1, 0, 0, 5, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}
#define SCALE_2 {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1}

static void test_matrix_product(void)
{
    /* The table of the description: column vectors, C = A * B. */
    static const float table[][3][16] = {
        {IDENTITY, ONE_TO_16, ONE_TO_16},
        {ONE_TO_16, IDENTITY, ONE_TO_16},
        {{0}, ONE_TO_16, {0}},
        {{1, 0, 0, 1, 0, 1, 0, 2, 0, 0, 1, 3, 0, 0, 0, 1},
         {1, 0, 0, 4, 0, 1, 0, -5, 0, 0, 1, .5f, 0, 0, 0, 1},
         {1, 0, 0, 5, 0, 1, 0, -3, 0, 0, 1, 3.5f, 0, 0, 0, 1}},
        {{2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 4, 0, 0, 0, 0, 1},
         {.5f, 0, 0, 0, 0, -1, 0, 0, 0, 0, .25f, 0, 0, 0, 0, 1},
         {1, 0, 0, 0, 0, -3, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}},
        {TURN_Z, TURN_Z, {-1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}},
        {TURN_Z, TURN_X, {0, 0, 1, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1}},
        {TURN_X, TURN_Z, {0, -1, 0, 0, 0, 0, -1, 0, 1, 0, 0, 0, 0, 0, 0, 1}},
        {MOVE_X5, SCALE_2, {2, 0, 0, 5, 0, 2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1}},
        {SCALE_2, MOVE_X5, {2, 0, 0, 10, 0, 2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1}},
        {{.6f, -.8f, 0, 0, .8f, .6f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1},
         {.6f, .8f, 0, 0, -.8f, .6f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1},
         IDENTITY},
        {{0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0},
         {0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0},
         {0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0}},
        {{1, 0, 2, 0, 0, 3, 0, 1, -1, 0, 1, 0, 0, 0, 0, 1},
         {2, 1, 0, 0, 0, 1, 0, 4, 1, 0, 1, 0, 0, 0, 2, 1},
         {4, 1, 2, 0, 0, 3, 2, 13, -1, -1, 1, 0, 0, 0, 2, 1}},
        {ONE_TO_16, ONE_TO_16,
         {90, 100, 110, 120, 202, 228, 254, 280, 314, 356, 398, 440, 426, 484, 542, 600}},
        {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0},
         {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 2, 0, 0, 0, 1},
         {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 2, 0, 0, 1, 2}},
    };
    for (int n = 0; n < COUNT(table); n++) {
        float a[16], b[16], want[16], out[16];
        transposed(a, table[n][0]);
        transposed(b, table[n][1]);
        transposed(want, table[n][2]);
        CHECK(clean_matrix_product(out, a, b) == 1, "case %d not done", n + 1);
        for (int i = 0; i < 16; i++)
            CHECK(fabsf(out[i] - want[i]) <= (n == 10 ? 3e-7f : 0.0f),
                  "case %d element %d: %g, not %g", n + 1, i, out[i], want[i]);
    }
    for (int n = 0; n < 500; n++) {
        float *a = guarded(0, 64), *b = guarded(1, 64), *out = guarded(2, 64);
        random_matrix(a, 100);
        random_matrix(b, 10);
        CHECK(clean_matrix_product(out, a, b) == 1, "not done");
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) {
                double want = 0, size = 0;
                for (int k = 0; k < 4; k++) {
                    double t = (double)b[4 * i + k] * a[4 * k + j];
                    want += t;
                    size += fabs(t);
                }
                CHECK(fabs(out[4 * i + j] - want) <= 4.001 * U * size, "random %d", n);
            }
        float same[16];
        memcpy(same, a, sizeof same);
        clean_matrix_product(same, same, b);
        CHECK(!memcmp(same, out, 64), "out = a");
        memcpy(same, b, sizeof same);
        clean_matrix_product(same, a, same);
        CHECK(!memcmp(same, out, 64), "out = b");
    }
    for (int i = 0; i < 16; i++)
        for (int sign = -1; sign <= 1; sign += 2) {
            /* One element that does not fit, in each place and sign. */
            float a[16] = IDENTITY, b[16] = {0}, out[16];
            a[5 * (i % 4)] = 1e30f;
            b[i] = (float)sign * 1e30f;
            CHECK(clean_matrix_product(out, a, b) == 0, "overflow at %d", i);
            b[i] = (float)sign * 1e8f;
            CHECK(clean_matrix_product(out, a, b) == 1, "large but finite at %d", i);
        }
}

static void test_point_transform(void)
{
    static const struct {
        float m[16], p[3], want[3];
    } table[] = {
        /* Cases of the description with w = 1. */
        {IDENTITY, {3, -4, 5}, {3, -4, 5}},
        {{1, 0, 0, 10, 0, 1, 0, -2, 0, 0, 1, .5f, 0, 0, 0, 1}, {1, 2, 3}, {11, 0, 3.5f}},
        {{2, 0, 0, 0, 0, 3, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1}, {1, -2, 4}, {2, -6, -4}},
        {TURN_Z, {1, 0, 0}, {0, 1, 0}},
        {TURN_X, {0, 2, 3}, {0, -3, 2}},
        {{.6f, -.8f, 0, 0, .8f, .6f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, {5, 10, 7}, {-5, 10, 7}},
        {{1, 2, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, {1, 3, -2}, {7, 3, -2}},
        {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0}, {6, -9, 3}, {6, -9, 3}},
        {{0}, {7, 8, 9}, {0, 0, 0}},
        {ONE_TO_16, {1, -1, 2}, {9, 21, 33}},
        {{0, -1, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, {2, 3, 4}, {-2, 2, 4}},
        {{0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 1}, {2, 3, 4}, {-3, 3, 4}},
    };
    for (int n = 0; n < COUNT(table); n++) {
        float m[16], out[3];
        transposed(m, table[n].m);
        CHECK(clean_point_transform(out, m, table[n].p) == 1, "case %d not done", n);
        for (int j = 0; j < 3; j++)
            CHECK(fabsf(out[j] - table[n].want[j]) <= (n == 5 ? 3e-6f : 0.0f),
                  "case %d coordinate %d: %g", n, j, out[j]);
    }
    for (int n = 0; n < 500; n++) {
        float *m = guarded(0, 64), *p = guarded(1, 12), *out = guarded(2, 12);
        random_matrix(m, 50);
        for (int j = 0; j < 3; j++)
            p[j] = uniform(-1000, 1000);
        CHECK(clean_point_transform(out, m, p) == 1, "not done");
        for (int j = 0; j < 3; j++) {
            double want = m[12 + j], size = fabs(want);
            for (int k = 0; k < 3; k++) {
                double t = (double)p[k] * m[4 * k + j];
                want += t;
                size += fabs(t);
            }
            CHECK(fabs(out[j] - want) <= 4.001 * U * size, "random %d", n);
        }
        clean_point_transform(p, m, p);
        CHECK(!memcmp(p, out, 12), "out = p");
        clean_point_transform(m, m, (float[3]){1, 2, 3});
    }
    for (int j = 0; j < 4; j++) {
        float m[16] = {0}, out[3], p[3] = {1e30f, 0, 0};
        m[j] = -1e30f;
        CHECK(clean_point_transform(out, m, p) == (j == 3), "overflow at %d", j);
    }
}

/* The regions K (cube) and V (pyramid) of the descriptions, turned to normals
 * that point outwards; V has unit normals when `unit` is set. */
static int region(float plane[6][4], char name, int unit)
{
    static const float k[6][4] = {{-1, 0, 0, -1}, {1, 0, 0, -1}, {0, -1, 0, -1},
                                  {0, 1, 0, -1}, {0, 0, -1, -1}, {0, 0, 1, -1}};
    static const float v[6][4] = {{-1, 0, -1, 0}, {1, 0, -1, 0}, {0, -1, -1, 0},
                                  {0, 1, -1, 0}, {0, 0, -1, 1}, {0, 0, 1, -10}};
    memcpy(plane, name == 'K' ? k : v, sizeof k);
    if (name == 'V' && unit)
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 3; j++)
                plane[i][j] *= sqrtf(.5f);
    return 6;
}

enum { OUTSIDE, PARTIAL, INSIDE };

static void test_sphere(void)
{
    static const struct {
        char region;
        float c[3], r;
        int want;
    } table[] = {
        {'K', {0, 0, 0}, .5f, INSIDE},     {'K', {0, 0, 0}, 1, INSIDE},
        {'K', {0, 0, 0}, 5, PARTIAL},      {'K', {1, 0, 0}, .25f, PARTIAL},
        {'K', {2, 0, 0}, 1, PARTIAL},      {'K', {2, 0, 0}, .875f, OUTSIDE},
        {'K', {0, -3, 0}, 1, OUTSIDE},     {'K', {1, 1, 1}, 0, INSIDE},
        {'K', {2, 2, 2}, 1.5f, PARTIAL},   {'V', {0, 0, 5}, 2, INSIDE},
        {'V', {0, 0, 5}, 4, PARTIAL},      {'V', {8, 0, 5}, 2, OUTSIDE},
        {'V', {8, 0, 5}, 2.25f, PARTIAL},  {'V', {0, 0, -2}, 2, OUTSIDE},
        {'V', {0, 0, 12}, 3, PARTIAL},
        /* The points of the other table. */
        {'K', {0, 0, 0}, 0, INSIDE},       {'K', {.5f, -.5f, .25f}, 0, INSIDE},
        {'K', {1, 0, 0}, 0, INSIDE},       {'K', {1, 1, 0}, 0, INSIDE},
        {'K', {1.125f, 0, 0}, 0, OUTSIDE}, {'K', {2, -2, 2}, 0, OUTSIDE},
        {'V', {0, 0, 5}, 0, INSIDE},       {'V', {5, 0, 5}, 0, INSIDE},
        {'V', {5.5f, 0, 5}, 0, OUTSIDE},   {'V', {0, 0, .5f}, 0, OUTSIDE},
        {'V', {0, 0, 1}, 0, INSIDE},       {'V', {0, 0, 11}, 0, OUTSIDE},
        {'V', {0, 0, -5}, 0, OUTSIDE},     {'V', {-10, 10, 10}, 0, INSIDE},
    };
    const float h = sqrtf(.5f);
    CleanView view = {1, 10, {{-h, -h}, {h, -h}, {-h, -h}, {h, -h}}};
    for (int n = 0; n < COUNT(table); n++) {
        float plane[6][4];
        int planes = region(plane, table[n].region, 1);
        const float *c = table[n].c;
        int got = clean_sphere_inside_convex(c, table[n].r, (const float(*)[4])plane, planes);
        CHECK(got == table[n].want, "case %d: %d", n + 1, got);
        if (table[n].region == 'V')
            CHECK(clean_sphere_in_view(&view, c, table[n].r) == (table[n].want != OUTSIDE),
                  "view, case %d", n + 1);
    }

    /* Random spheres against a reference in double. */
    int seen[2] = {0, 0};
    for (int n = 0; n < 20000; n++) {
        CleanView *v = guarded(0, sizeof *v);
        float *c = guarded(1, 12);
        double angle[2] = {uniform(.2f, 1.3f), uniform(.2f, 1.3f)};
        v->near_z = uniform(.1f, 2);
        v->far_z = uniform(50, 500);
        for (int k = 0; k < 4; k++) {
            v->side[k][0] = (float)((k & 1 ? 1 : -1) * cos(angle[k / 2]));
            v->side[k][1] = (float)-sin(angle[k / 2]);
        }
        for (int j = 0; j < 3; j++)
            c[j] = uniform(j == 2 ? -50.0f : -400.0f, j == 2 ? 600.0f : 400.0f);
        float r = n % 4 ? uniform(0, 60) : 0;
        double most = fmax((double)v->near_z - c[2], (double)c[2] - v->far_z);
        for (int k = 0; k < 4; k++)
            most = fmax(most, (double)v->side[k][0] * c[k / 2] + (double)v->side[k][1] * c[2]);
        double gap = most - r;
        if (n % 5 == 0) {
            /* Exact contact, up to rounding: must never be rejected. */
            r = (float)fmax(most, 0);
            gap = most - r;
        }
        int got = clean_sphere_in_view(v, c, r);
        if (gap <= 1e-6 * r)
            CHECK(got == 1, "rejected with gap %g", gap);
        else if (gap > 5e-3)
            CHECK(got == 0, "kept with gap %g", gap);
        seen[got]++;
    }
    CHECK(seen[0] > 1000 && seen[1] > 1000, "one-sided: %d %d", seen[0], seen[1]);

    for (int n = 0; n < 20000; n++) {
        int planes = below(12);
        float(*plane)[4] = guarded(0, (size_t)planes * 16);
        float *c = guarded(1, 12), r = uniform(0, 30);
        double most = -INFINITY;
        for (int j = 0; j < 3; j++)
            c[j] = uniform(-20, 20);
        for (int i = 0; i < planes; i++) {
            float q[4];
            random_turn(q);
            double len = sqrt((double)q[0] * q[0] + (double)q[1] * q[1] + (double)q[2] * q[2]);
            for (int j = 0; j < 3; j++)
                plane[i][j] = (float)(q[j] / len);
            plane[i][3] = uniform(-80, 10);
            most = fmax(most, (double)plane[i][0] * c[0] + (double)plane[i][1] * c[1] +
                                  (double)plane[i][2] * c[2] + plane[i][3]);
        }
        if (fabs(most - r) < 1e-3 || fabs(most + r) < 1e-3)
            continue;
        int got = clean_sphere_inside_convex(c, r, (const float(*)[4])plane, planes);
        int want = most <= -r ? INSIDE : most > r ? OUTSIDE : PARTIAL;
        CHECK(got == want, "%d planes: %d, not %d", planes, got, want);
    }
}

static void test_box(void)
{
    static const struct {
        char region;
        float c[3], e[3];
        int inside;
    } table[] = {
        {'K', {0, 0, 0}, {.5f, .5f, .5f}, 1},     {'K', {0, 0, 0}, {1, 1, 1}, 1},
        {'K', {0, 0, 0}, {4, 4, 4}, 0},           {'K', {1, 0, 0}, {.25f, .25f, .25f}, 0},
        {'K', {2, 0, 0}, {1, 1, 1}, 0},           {'K', {2, 0, 0}, {.875f, 1, 1}, 0},
        {'K', {0, 0, -4}, {1, 8, 1}, 0},          {'K', {1, 1, 1}, {0, 0, 0}, 1},
        {'K', {0, 0, 0}, {3, 0, 0}, 0},           {'V', {0, 0, 5}, {1, 1, 1}, 1},
        {'V', {0, 0, 5}, {3, 1, 2}, 1},           {'V', {8, 0, 5}, {1, 1, 1}, 0},
        {'V', {8, 0, 5}, {2, 1, 1}, 0},           {'V', {0, 0, .25f}, {.5f, .5f, .5f}, 0},
        {'V', {12, 0, 11}, {1, 1, 1.5f}, 0},
    };
    for (int n = 0; n < COUNT(table); n++) {
        float plane[6][4], min[3], max[3];
        int planes = region(plane, table[n].region, 0);
        for (int j = 0; j < 3; j++) {
            min[j] = table[n].c[j] - table[n].e[j];
            max[j] = table[n].c[j] + table[n].e[j];
        }
        CHECK(clean_box_inside_convex(min, max, (const float(*)[4])plane, planes) ==
                  table[n].inside, "case %d", n + 1);
    }
    int seen[2] = {0, 0};
    for (int n = 0; n < 40000; n++) {
        int planes = below(12);
        float(*plane)[4] = guarded(0, (size_t)planes * 16);
        float *min = guarded(1, 12), *max = guarded(2, 12);
        for (int j = 0; j < 3; j++) {
            min[j] = uniform(-10, 10);
            max[j] = min[j] + uniform(0, 5);
        }
        double most = -INFINITY;
        for (int i = 0; i < planes; i++) {
            for (int j = 0; j < 3; j++)
                plane[i][j] = below(5) ? uniform(-3, 3) : (below(2) ? 0.0f : -0.0f);
            plane[i][3] = uniform(-90, 5);
            for (int corner = 0; corner < 8; corner++)
                most = fmax(most, (double)plane[i][0] * (corner & 1 ? max[0] : min[0]) +
                                      (double)plane[i][1] * (corner & 2 ? max[1] : min[1]) +
                                      (double)plane[i][2] * (corner & 4 ? max[2] : min[2]) +
                                      plane[i][3]);
        }
        if (fabs(most) < 1e-3)
            continue;
        int got = clean_box_inside_convex(min, max, (const float(*)[4])plane, planes);
        CHECK(got == (most <= 0), "%d planes: %d, largest %g", planes, got, most);
        seen[got]++;
    }
    CHECK(seen[0] > 1000 && seen[1] > 1000, "one-sided: %d %d", seen[0], seen[1]);
}

/* ---- 02 ------------------------------------------------------------------ */

/* The rotation a unit quaternion stands for, from its definition: v turns into
 * v + 2 w (u x v) + 2 u x (u x v), with u = (x, y, z). Row i is where axis i goes. */
static void turn_rows(double m[3][3], const float q[4])
{
    for (int i = 0; i < 3; i++) {
        double v[3] = {i == 0, i == 1, i == 2}, a[3], b[3];
        for (int j = 0; j < 3; j++) {
            int k = (j + 1) % 3, l = (j + 2) % 3;
            a[j] = q[k] * v[l] - q[l] * v[k];
        }
        for (int j = 0; j < 3; j++) {
            int k = (j + 1) % 3, l = (j + 2) % 3;
            b[j] = q[k] * a[l] - q[l] * a[k];
        }
        for (int j = 0; j < 3; j++)
            m[i][j] = v[j] + 2 * q[3] * a[j] + 2 * b[j];
    }
}

static void test_turns(void)
{
    float quarter[1][4] = {{0, 0, sqrtf(.5f), sqrtf(.5f)}}, m[1][16];
    clean_turns(m, (const float(*)[4])quarter, 1);
    CHECK(fabsf(m[0][0]) < 3e-7f && fabsf(m[0][1] - 1) < 3e-7f && m[0][2] == 0,
          "x axis goes to (%g %g %g)", m[0][0], m[0][1], m[0][2]);
    for (int round = 0; round < 40; round++)
        for (int n = 0; n <= 13; n++) {
            /* Even rounds: apart. Odd rounds: out starts where q does. */
            float(*out)[16] = guarded(0, (size_t)n * 64);
            float(*q)[4] = round & 1 ? (float(*)[4])out : guarded(1, (size_t)n * 16);
            float before[13][16], kept[13][4];
            for (int k = 0; k < n * 16; k++)
                ((float *)out)[k] = 1000.0f + (float)k;
            for (int k = 0; k < n; k++)
                random_turn(q[k]);
            memcpy(before, out, (size_t)n * 64);
            memcpy(kept, q, (size_t)n * 16);
            clean_turns(out, (const float(*)[4])q, n);
            for (int k = 0; k < n; k++) {
                double want[3][3];
                turn_rows(want, kept[k]);
                for (int i = 0; i < 3; i++) {
                    for (int j = 0; j < 3; j++)
                        CHECK(fabs(out[k][4 * i + j] - want[i][j]) < 5e-7,
                              "n %d, turn %d, (%d, %d)", n, k, i, j);
                    CHECK(out[k][4 * i + 3] == 0, "fourth column");
                }
                CHECK(!memcmp(out[k] + 12, before[k] + 12, 16), "row 3 of %d of %d", k, n);
            }
        }
}

static void test_skeleton(void)
{
    static double want[255][16], size[255][16];
    for (int round = 0; round < 60; round++) {
        int n = round < 10 ? round + 1 : round == 10 ? 255 : 1 + below(120);
        float(*own)[16] = guarded(0, (size_t)n * 64), (*out)[16] = guarded(1, (size_t)n * 64);
        uint16_t *parent = guarded(2, (size_t)n * 2);
        float *place = round & 1 ? guarded(3, 64) : NULL;
        if (place)
            random_matrix(place, 1);
        for (int k = 0; k < n; k++) {
            float q[1][4];
            random_turn(q[0]);
            own[k][12] = uniform(-1, 1);
            own[k][13] = uniform(-1, 1);
            own[k][14] = uniform(-1, 1);
            own[k][15] = 1;
            clean_turns(own + k, (const float(*)[4])q, 1);
            if (round % 3 == 0)
                own[k][3] = uniform(-.1f, .1f); /* not only affine matrices */
            parent[k] = (uint16_t)(k == 0 ? 0xffff : below(3) ? k - 1 : below(k));
        }
        CHECK(clean_skeleton(out, (const float(*)[16])own, parent, n, place) == 1, "not done");
        for (int k = 0; k < n; k++)
            for (int i = 0; i < 4; i++)
                for (int j = 0; j < 4; j++) {
                    double s = 0, t = 0;
                    if (k == 0 && !place) {
                        s = own[k][4 * i + j];
                        t = fabs(s);
                    } else {
                        for (int l = 0; l < 4; l++) {
                            double up = k ? want[parent[k]][4 * l + j] : place[4 * l + j];
                            double us = k ? size[parent[k]][4 * l + j] : fabs(up);
                            s += own[k][4 * i + l] * up;
                            t += fabs(own[k][4 * i + l]) * us;
                        }
                    }
                    want[k][4 * i + j] = s;
                    size[k][4 * i + j] = t;
                    CHECK(fabs(out[k][4 * i + j] - s) <= 5 * (k + 1) * U * t,
                          "bone %d of %d: %g, not %g", k, n, out[k][4 * i + j], s);
                }
    }
    float own[5][16], out[5][16];
    uint16_t parent[5] = {0, 0, 1, 2, 3};
    for (int k = 0; k < 5; k++) {
        memset(own[k], 0, 64);
        for (int i = 0; i < 4; i++)
            own[k][5 * i] = 1;
    }
    own[1][0] = own[4][0] = 1e30f;
    CHECK(clean_skeleton(out, (const float(*)[16])own, parent, 4, NULL) == 1, "finite");
    CHECK(clean_skeleton(out, (const float(*)[16])own, parent, 5, NULL) == 0, "overflow");
}

/* ---- 03 ------------------------------------------------------------------ */

static void small_turn(double q[4], const int v[3], float unit)
{
    double s = 1;
    for (int j = 0; j < 3; j++) {
        q[j] = (float)v[j] * unit;
        s -= q[j] * q[j];
    }
    q[3] = s > 0 ? sqrt(s) : 0;
}

/* Expected mix; returns the cosine without its sign. */
static double mixed(double out[4], const double a[4], const double b[4], double u)
{
    double c = 0;
    for (int j = 0; j < 4; j++)
        c += a[j] * b[j];
    for (int j = 0; j < 4; j++)
        out[j] = (1 - u) * a[j] + (c < 0 ? -u : u) * b[j];
    return fabs(c);
}

static void test_tracks(void)
{
    int refused = 0, accepted = 0;
    for (int round = 0; round < 30000; round++) {
        int n = 1 + (round % 3 ? below(9) : below(200)), blend = below(2);
        int16_t *time = guarded(0, (size_t)n * 2), *k16 = guarded(1, (size_t)n * 6);
        int8_t *k8 = guarded(2, (size_t)n * 3);
        float *places = guarded(3, (size_t)n * 12);
        int start = round % 7 ? below(400) - 200 : -32768;
        int step = round % 7 ? 1 + below(30) : 65535 / n;
        for (int i = 0; i < n; i++) {
            time[i] = (int16_t)start;
            start += 1 + below(step);
            for (int j = 0; j < 3; j++) {
                /* A walk, so that neighbours are sometimes close. */
                int v = i && below(8) ? k8[3 * (i - 1) + j] + below(21) - 10 : below(255) - 127;
                v = v < -127 ? -127 : v > 127 ? 127 : v;
                k8[3 * i + j] = (int8_t)v;
                k16[3 * i + j] = (int16_t)(v * 256 + below(255));
                places[3 * i + j] = uniform(-500, 500);
            }
        }
        CleanTrack track = {time, NULL, n, blend};
        /* On a key, on a border, between keys, and outside the range. */
        float t = time[below(n)];
        switch (below(5)) {
        case 0: break;
        case 1: t += uniform(-1, 1); break;
        case 2: t = uniform((float)time[0] - 5, (float)time[n - 1] + 5); break;
        case 3: t = nextafterf(t, -INFINITY); break;
        default: t = below(50) ? t : (below(2) ? 1e30f : -1e30f); break;
        }
        if (fabsf(t) < FLT_MIN)
            t = 0; /* NEON sees no difference */
        int i = 0;
        while (i + 1 < n && time[i + 1] <= t)
            i++;
        int mix = blend && i + 1 < n && time[i] <= t;
        double u = mix ? ((double)t - time[i]) / (time[i + 1] - time[i]) : 0;
        float close = uniform(.9f, .999f);

        for (int bits = 8; bits <= 16; bits += 8) {
            float unit = bits == 8 ? 1 / 128.0f : 1 / 32768.0f;
            if (round % 11 == 0)
                unit *= .5f;
            int v[2][3];
            for (int key = 0; key < 1 + mix; key++)
                for (int j = 0; j < 3; j++)
                    v[key][j] = bits == 8 ? k8[3 * (i + key) + j] : k16[3 * (i + key) + j];
            double a[4], b[4], want[4], c = 1;
            small_turn(a, v[0], unit);
            memcpy(want, a, sizeof want);
            if (mix) {
                small_turn(b, v[1], unit);
                c = mixed(want, a, b, u);
            }
            if (fabs(c - close) < 1e-4)
                continue;
            int expected = !mix || c >= close;
            float *q = guarded(4, 16);
            for (int j = 0; j < 4; j++)
                q[j] = 77;
            track.key = bits == 8 ? (const void *)k8 : (const void *)k16;
            int got = (bits == 8 ? clean_read_turn8 : clean_read_turn16)(q, &track, t, unit, close);
            CHECK(got == expected, "%d bits, key %d of %d: %d", bits, i, n, got);
            for (int j = 0; j < 4; j++) {
                /* w loses precision near 0, where the root is steep. */
                double room = j < 3 ? 3e-7 : a[3] > .05 && (!mix || b[3] > .05) ? 5e-6 : 1e-3;
                if (expected)
                    CHECK(fabs(q[j] - want[j]) <= room, "%d bits, key %d of %d, t %g, %d: %g, not %g",
                          bits, i, n, t, j, q[j], want[j]);
                else
                    CHECK(q[j] == 77, "wrote while refusing");
            }
            if (mix)
                got ? accepted++ : refused++;
        }

        track.key = places;
        float *p = guarded(4, 12);
        clean_read_place(p, &track, t);
        for (int j = 0; j < 3; j++) {
            double want = places[3 * i + j];
            if (mix)
                want = (1 - u) * want + u * places[3 * i + 3 + j];
            CHECK(fabs(p[j] - want) <= (mix ? 2e-4 : 0), "place, key %d of %d: %g, not %g", i, n, p[j], want);
        }
    }
    CHECK(refused > 1000 && accepted > 1000, "one-sided: %d %d", refused, accepted);
}

static void test_track_zero(void)
{
    static const int16_t time[4] = {-3, 0, 2, 5};
    static const float key[12] = {1, 1, 1, 2, 2, 2, 4, 4, 4, 8, 8, 8};
    static const float t[6] = {-0.0f, 0, -.5f, -9, 1, 5}, held[6] = {2, 2, 1, 1, 2, 8};
    static const float blended[6] = {2, 2, 1 + 2.5f / 3, 1, 3, 8};
    for (int n = 0; n < 6; n++)
        for (int blend = 0; blend < 2; blend++) {
            CleanTrack track = {time, key, 4, blend};
            float p[3], want = (blend ? blended : held)[n];
            clean_read_place(p, &track, t[n]);
            CHECK(fabsf(p[0] - want) < 3e-7f, "t %g, blend %d: %g, not %g", t[n], blend, p[0], want);
        }
}

static void test_mixes(void)
{
    for (int round = 0; round < 5000; round++) {
        float *a = guarded(0, 16), *b = guarded(1, 16), *out = guarded(2, 16);
        float u = round % 10 == 0 ? 0 : round % 10 == 1 ? 1 : uniform(0, 1);
        random_turn(a);
        random_turn(b);
        if (round % 3) {
            /* Near a, or near -a. */
            float s = round % 3 == 1 ? 1.0f : -1.0f;
            for (int j = 0; j < 4; j++)
                b[j] = s * (a[j] + .1f * b[j]);
        }
        double da[4], db[4], want[4];
        for (int j = 0; j < 4; j++) {
            da[j] = a[j];
            db[j] = b[j];
            out[j] = 77;
        }
        double c = mixed(want, da, db, u);
        float close = .9f;
        if (fabs(c - close) < 1e-5)
            continue;
        int got = clean_mix_turns(out, a, b, u, close);
        CHECK(got == (c >= close), "cosine %g: %d", c, got);
        for (int j = 0; j < 4; j++) {
            CHECK(got ? fabs(out[j] - want[j]) < 3e-7 : out[j] == 77, "component %d", j);
            if (got && u == 0)
                CHECK(out[j] == a[j], "start is not a");
            if (got && u == 1)
                CHECK(fabsf(out[j]) == fabsf(b[j]), "end is not b");
        }
        if (got) {
            float keep[4];
            memcpy(keep, a, 16);
            clean_mix_turns(a, a, b, u, close);
            CHECK(!memcmp(a, out, 16), "out = a");
            clean_mix_turns(b, keep, b, u, close);
            CHECK(!memcmp(b, out, 16), "out = b");
        }

        float *p = guarded(3, 12), *q = guarded(4, 12), *r = guarded(5, 12);
        for (int j = 0; j < 3; j++) {
            p[j] = uniform(-1000, 1000);
            q[j] = uniform(-1, 1);
        }
        clean_mix_places(r, p, q, u);
        for (int j = 0; j < 3; j++) {
            CHECK(fabs(r[j] - ((1.0 - u) * p[j] + (double)u * q[j])) < 2e-4, "place %d", j);
            if (u == 0 || u == 1)
                CHECK(r[j] == (u == 0 ? p : q)[j], "place at an end");
        }
        clean_mix_places(q, p, q, u);
        CHECK(!memcmp(q, r, 12), "places, out = b");
    }
}

/* ---- 04 ------------------------------------------------------------------ */

static void test_skin(void)
{
    for (int round = 0; round < 200; round++) {
        int n = round < 12 ? round : below(300), bones = 1 + below(63);
        float(*bone)[16] = guarded(0, (size_t)bones * 64);
        CleanSkin3 *p3 = guarded(1, (size_t)n * sizeof *p3);
        CleanSkin1 *p1 = guarded(2, (size_t)n * sizeof *p1);
        float(*out3)[4] = guarded(3, (size_t)n * 16), (*out1)[4] = guarded(4, (size_t)n * 16);
        for (int k = 0; k < bones; k++)
            random_matrix(bone[k], 3);
        for (int k = 0; k < n; k++) {
            for (int j = 0; j < 3; j++) {
                p3[k].place[j] = p1[k].place[j] = uniform(-2, 2);
                p3[k].weight[j] = uniform(0, 1);
            }
            for (int j = 0; j < 4; j++)
                p3[k].bone[j] = p1[k].bone[j] = 255; /* unused ones must stay unused */
            for (int j = 0; j < 3; j++)
                p3[k].bone[j] = (uint8_t)(4 * below(bones));
            p1[k].bone[0] = k && below(3) ? p1[k - 1].bone[0] : p3[k].bone[0];
            p3[k].unused = NAN;
        }
        CHECK(clean_skin3(out3, p3, n, (const float(*)[16])bone) == 1, "skin3 not done");
        CHECK(clean_skin1(out1, p1, n, (const float(*)[16])bone) == 1, "skin1 not done");
        for (int k = 0; k < n; k++)
            for (int j = 0; j < 4; j++) {
                double want3 = 0, want1 = 0;
                for (int i = 0; i < 4; i++) {
                    double x = i < 3 ? p3[k].place[i] : 1;
                    for (int b = 0; b < 3; b++)
                        want3 += p3[k].weight[b] * x * bone[p3[k].bone[b] / 4][4 * i + j];
                    want1 += x * bone[p1[k].bone[0] / 4][4 * i + j];
                }
                CHECK(fabs(out3[k][j] - want3) < 2e-5, "skin3 point %d: %g, not %g", k, out3[k][j], want3);
                CHECK(fabs(out1[k][j] - want1) < 5e-6, "skin1 point %d: %g, not %g", k, out1[k][j], want1);
            }
        clean_skin3((float(*)[4])(void *)p3, p3, n, (const float(*)[16])bone);
        clean_skin1((float(*)[4])(void *)p1, p1, n, (const float(*)[16])bone);
        CHECK(!memcmp(p3, out3, (size_t)n * 16), "skin3, out = p");
        CHECK(!memcmp(p1, out1, (size_t)n * 16), "skin1, out = p");
        if (n) {
            memset(bone, 0, (size_t)bones * 64);
            bone[0][0] = -1e30f;
            CleanSkin3 far3 = {{1e30f, 0, 0}, {0, 0, 0, 0}, {1, 0, 0}, 0};
            CleanSkin1 far1 = {{1e30f, 0, 0}, {0, 0, 0, 0}};
            float out[1][4];
            CHECK(clean_skin3(out, &far3, 1, (const float(*)[16])bone) == 0, "skin3 overflow");
            CHECK(clean_skin1(out, &far1, 1, (const float(*)[16])bone) == 0, "skin1 overflow");
        }
    }
}

static void test_normals(void)
{
    static const float flat[3][4] = {{0, 0, 0, 9}, {2, 0, 0, 0}, {0, 3, 0, 0}};
    static const int16_t one[1][6] = {{0, 1, 2, -1, -1, -1}};
    float up[1][4];
    clean_face_normals(up, flat, one, 1);
    CHECK(up[0][0] == 0 && up[0][1] == 0 && up[0][2] == 6 && up[0][3] == 9, "flat face");
    for (int n = 0; n < 200; n++) {
        int points = 3 + below(900);
        float(*point)[4] = guarded(0, (size_t)points * 16), (*out)[4] = guarded(1, (size_t)n * 16);
        int16_t(*face)[6] = guarded(2, (size_t)n * 12);
        for (int i = 0; i < 4 * points; i++)
            ((float *)point)[i] = uniform(-10, 10);
        for (int k = 0; k < n; k++)
            for (int j = 0; j < 6; j++)
                face[k][j] = (int16_t)(j < 3 ? below(points) : -1);
        clean_face_normals(out, (const float(*)[4])point, (const int16_t(*)[6])face, n);
        for (int k = 0; k < n; k++) {
            const float *a = point[face[k][0]], *b = point[face[k][1]], *c = point[face[k][2]];
            for (int j = 0; j < 3; j++) {
                int l = (j + 1) % 3, m = (j + 2) % 3;
                double want = ((double)b[l] - a[l]) * ((double)c[m] - b[m]) -
                              ((double)b[m] - a[m]) * ((double)c[l] - b[l]);
                CHECK(fabs(out[k][j] - want) < 2e-4, "face %d of %d: %g, not %g", k, n, out[k][j], want);
            }
            CHECK(out[k][3] == a[3], "fourth coordinate");
        }
    }
}

/* Six times the signed volume enclosed by a surface. */
static double volume6(const float (*p)[3], const uint16_t *index, int indices)
{
    double sum = 0;
    for (int i = 0; i < indices; i += 3) {
        const float *a = p[index[i]], *b = p[index[i + 1]], *c = p[index[i + 2]];
        for (int j = 0; j < 3; j++) {
            int l = (j + 1) % 3, m = (j + 2) % 3;
            sum += a[j] * ((double)b[l] * c[m] - (double)b[m] * c[l]);
        }
    }
    return sum;
}

static void test_shadow(void)
{
    enum { SIDE = 20, POINTS = CLEAN_SHADOW_POINTS };
    static int16_t face_list[2 * SIDE * SIDE][3], edge_list[4 * SIDE * SIDE][2];
    static uint8_t uses[2 * POINTS][64];
    for (int round = 0; round < 60; round++) {
        /* A bumpy sheet with holes, its points scattered over the numbers. Its
         * lit side is up (+z) and the light goes down. */
        int side = round < 5 ? 1 : 1 + below(SIDE), faces = 0, edges = 0, points = POINTS;
        float(*point)[4] = guarded(0, (size_t)points * 16);
        static int16_t number[(SIDE + 1) * (SIDE + 1)];
        static uint8_t taken[POINTS];
        memset(taken, 0, sizeof taken);
        for (int i = 0; i < 4 * points; i++)
            ((float *)point)[i] = NAN;
        for (int i = 0; i < (side + 1) * (side + 1); i++) {
            int at;
            do
                at = i ? below(points) : points - 1;
            while (taken[at]);
            taken[at] = 1;
            number[i] = (int16_t)at;
            point[at][0] = (float)(i % (side + 1));
            point[at][1] = (float)(i / (side + 1));
            point[at][2] = uniform(0, .5f);
        }
        for (int y = 0; y < side; y++)
            for (int x = 0; x < side; x++) {
                int c = y * (side + 1) + x;
                int16_t a = number[c], b = number[c + 1], d = number[c + side + 1], e = number[c + side + 2];
                if (round >= 5 && !below(6))
                    continue;
                int16_t two[2][3] = {{a, b, e}, {a, e, d}};
                memcpy(face_list[faces], two, sizeof two);
                faces += 2;
            }
        if (!faces)
            continue;
        /* The outline: sides of faces with no neighbour, against the face's
         * own direction, which is what closes the surface. */
        for (int k = 0; k < faces; k++)
            for (int j = 0; j < 3; j++) {
                int16_t a = face_list[k][j], b = face_list[k][(j + 1) % 3];
                int paired = 0;
                for (int l = 0; l < faces && !paired; l++)
                    for (int m = 0; m < 3; m++)
                        paired |= face_list[l][m] == b && face_list[l][(m + 1) % 3] == a;
                if (!paired) {
                    edge_list[edges][0] = b;
                    edge_list[edges++][1] = a;
                }
            }
        int16_t(*face)[3] = guarded_copy(1, face_list, (size_t)faces * 6);
        int16_t(*edge)[2] = guarded_copy(2, edge_list, (size_t)edges * 4);
        float *away = guarded_copy(3, (float[3]){.5f, -.25f, -8}, 12);
        int used = 0, want_indices = 6 * (faces + edges);
        memset(taken, 0, sizeof taken);
        for (int i = 0; i < 3 * faces; i++)
            if (!taken[((int16_t *)face)[i]]) {
                taken[((int16_t *)face)[i]] = 1;
                used++;
            }
        /* Exactly the room needed, ending at the guard. */
        float(*out)[3] = guarded(4, (size_t)used * 24);
        uint16_t *index = guarded(5, (size_t)want_indices * 2);
        int indices = -1;
        int got = clean_shadow_volume(out, index, &indices, (const float(*)[4])point, away,
                                      (const int16_t(*)[2])edge, edges, (const int16_t(*)[3])face,
                                      faces, 2 * used, want_indices);
        CHECK(got == 2 * used, "%d points, not %d", got, 2 * used);
        CHECK(indices == want_indices, "%d indices, not %d", indices, want_indices);
        if (got != 2 * used || indices != want_indices)
            continue;

        /* Closed and consistently turned: each directed side is matched by its
         * reverse. Also no repeated points. */
        memset(uses, 0, sizeof uses);
        long balance = 0, mismatched = 0;
        for (int i = 0; i < indices; i++) {
            int a = index[i], b = index[i % 3 == 2 ? i - 2 : i + 1];
            int ahead = 0, back = 0;
            CHECK(a < got, "index out of range");
            for (int l = 0; l < indices; l++) {
                int c = index[l], d = index[l % 3 == 2 ? l - 2 : l + 1];
                ahead += c == a && d == b;
                back += c == b && d == a;
            }
            mismatched += ahead != back;
            balance += ahead - back;
            if (side > 8 && i > 600)
                break; /* the search is quadratic */
        }
        CHECK(mismatched == 0, "%ld open sides (balance %ld)", mismatched, balance);
        for (int i = 0; i < got; i++)
            for (int l = 0; l < i; l++)
                if (!memcmp(out[i], out[l], 12))
                    CHECK(0, "points %d and %d are the same", i, l);

        /* Lit faces come out reversed, and their area seen from the light
         * times the drop is the volume, inside out as described. */
        double area = 0;
        for (int k = 0; k < faces; k++) {
            const float *a = point[face[k][0]], *b = point[face[k][1]], *c = point[face[k][2]];
            for (int j = 0; j < 3; j++) {
                int l = (j + 1) % 3, m = (j + 2) % 3;
                area += .5 * away[j] * (((double)b[l] - a[l]) * ((double)c[m] - a[m]) -
                                        ((double)b[m] - a[m]) * ((double)c[l] - a[l]));
            }
        }
        double v = volume6((const float(*)[3])out, index, indices) / 6;
        CHECK(fabs(v - area) < 1e-3 * fabs(area), "volume %g, not %g", v, area);

        /* Each asked triangle is there, with its turning. */
        int lit = 0, copies = 0, sides = 0;
        for (int i = 0; i < indices; i += 3) {
            const float *t[3] = {out[index[i]], out[index[i + 1]], out[index[i + 2]]};
            for (int k = 0; k < faces; k++)
                for (int s = 0; s < 3; s++) {
                    int same = 1, moved = 1;
                    for (int j = 0; j < 3; j++) {
                        const float *back = point[face[k][(s + 3 - j) % 3]];
                        const float *on = point[face[k][(s + j) % 3]];
                        for (int d = 0; d < 3; d++) {
                            same &= t[j][d] == back[d];
                            moved &= t[j][d] == on[d] + away[d];
                        }
                    }
                    lit += same;
                    copies += moved;
                }
            for (int k = 0; k < edges; k++)
                for (int s = 0; s < 3; s++) {
                    const float *a = point[edge[k][0]], *b = point[edge[k][1]];
                    int same = 1;
                    for (int d = 0; d < 3; d++)
                        same &= t[s][d] == a[d] && t[(s + 1) % 3][d] == a[d] + away[d] &&
                                t[(s + 2) % 3][d] == b[d];
                    sides += same;
                }
        }
        CHECK(lit == faces && copies == faces && sides == edges,
              "%d lit, %d displaced of %d faces; %d of %d sides", lit, copies, faces, sides, edges);

        for (int s = 0; s < 2; s++) {
            got = clean_shadow_volume(out, index, &indices, (const float(*)[4])point, away,
                                      (const int16_t(*)[2])edge, edges, (const int16_t(*)[3])face,
                                      faces, 2 * used - (s == 0), want_indices - (s == 1));
            CHECK(got == 0 && indices == 0, "too little room accepted");
        }
        face[faces - 1][2] = -1;
        got = clean_shadow_volume(out, index, &indices, (const float(*)[4])point, away,
                                  (const int16_t(*)[2])edge, edges, (const int16_t(*)[3])face,
                                  faces, 2 * used, want_indices);
        CHECK(got == 0, "negative point number accepted");
    }
}

/* ---- 05 ------------------------------------------------------------------ */

/* Objects live scattered in one block, as the query finds them: a box and a
 * flag at some offset, reached through an item with unrelated high bits. */
enum { MOVING = 100, STILL = 3000, PLACES = 4096, STRIDE = 64, BLOCK = PLACES * STRIDE };

typedef struct {
    float box[6];
    int always;
    uint32_t item;
} Object;

typedef struct {
    CleanWorld *w;
    int list[MOVING + STILL], count, stop_after;
    uint32_t item[MOVING + STILL];
    /* For the test of lists that change during a visit. */
    int change_at;
    CleanWorld after;
} Visits;

static int remember(void *user, int list, uint32_t item)
{
    Visits *v = user;
    v->list[v->count] = list;
    v->item[v->count++] = item;
    if (v->count == v->change_at) {
        /* The old lists are gone: using them again shows up as wrong items. */
        memset((void *)(uintptr_t)v->w->moving.items, 0, (size_t)v->w->moving.count * 4);
        memset((void *)(uintptr_t)v->w->still.items, 0, (size_t)v->w->still.count * 4);
        *v->w = v->after;
    }
    return v->count == v->stop_after;
}

static int by_min(const void *a, const void *b)
{
    float x = ((const Object *)a)->box[0], y = ((const Object *)b)->box[0];
    return (x > y) - (x < y);
}

static int by_middle(const void *a, const void *b)
{
    const float *p = ((const Object *)a)->box, *q = ((const Object *)b)->box;
    float x = (p[0] + p[3]) * .5f, y = (q[0] + q[3]) * .5f;
    return (x > y) - (x < y);
}

static int overlap(const float *box, const float *min, const float *max)
{
    for (int j = 0; j < 3; j++)
        if (box[j] > max[j] || box[3 + j] < min[j])
            return 0;
    return 1;
}

static void random_box(float box[6], float world, float size, int grid)
{
    for (int j = 0; j < 3; j++) {
        float at = uniform(-world, world), wide = uniform(0, size);
        if (grid) { /* whole numbers make contact at the border common */
            at = floorf(at);
            wide = floorf(wide);
        }
        box[j] = j == 1 ? at * .01f : at;
        box[3 + j] = box[j] + wide;
    }
}

static void test_boxes(void)
{
    static Object moving[MOVING], still[STILL];
    static int place[PLACES];
    static Visits seen, first_seen;
    uint8_t *block = guarded(0, BLOCK);
    long touched = 0;
    for (int i = 0; i < PLACES; i++)
        place[i] = i;
    for (int round = 0; round < 300; round++) {
        int grid = round & 1, movings = below(MOVING + 1);
        int stills = round % 5 == 0 ? below(30) : below(STILL + 1);
        int rare = round % 3 == 0 ? 1 << 30 : round % 3 == 1 ? 50 : 3;
        float world = round % 7 ? 100 : 3000, widest = 0;
        for (int i = 0; i < movings; i++)
            random_box(moving[i].box, world, 8, grid);
        for (int i = 0; i < stills; i++) {
            random_box(still[i].box, world, below(20) ? 5 : 20, grid);
            widest = fmaxf(widest, (still[i].box[3] - still[i].box[0]) * .5f);
        }
        qsort(moving, (size_t)movings, sizeof *moving, by_min);
        qsort(still, (size_t)stills, sizeof *still, by_middle);

        /* The box or the flag may be the last thing in the object. */
        CleanWorld w = {0};
        w.base = block;
        w.mask = BLOCK - 1;
        w.box_at = round & 2 ? 40 : 4;
        w.flag_at = round & 2 ? (uint32_t)below(40) : 28 + (uint32_t)below(36);
        w.flag_bit = (uint8_t)(round % 4 ? 1 << below(8) : 0x81);
        w.widest = widest;
        uint32_t *m = guarded(1, (size_t)movings * 4), *s = guarded(2, (size_t)stills * 4);
        w.moving = (CleanList){m, movings};
        w.still = (CleanList){s, stills};

        for (int i = 0; i < BLOCK; i++)
            block[i] = (uint8_t)next();
        for (int i = PLACES - 1; i > 0; i--) {
            int j = below(i + 1), p = place[i];
            place[i] = place[j];
            place[j] = p;
        }
        for (int i = 0; i < movings + stills; i++) {
            Object *o = i < movings ? &moving[i] : &still[i - movings];
            uint8_t *at = block + place[i] * STRIDE;
            /* An `always` object sits anywhere: give some places a new box. */
            o->always = !below(rare);
            if (o->always)
                random_box(o->box, world, 60, grid);
            o->item = (next() & ~w.mask) | (uint32_t)(place[i] * STRIDE);
            memcpy(at + w.box_at, o->box, sizeof o->box);
            at[w.flag_at] &= (uint8_t)~w.flag_bit; /* the other bits are noise */
            if (o->always)
                at[w.flag_at] |= w.flag_bit & (uint8_t)-w.flag_bit;
            (i < movings ? m : s)[i < movings ? i : i - movings] = o->item;
        }

        for (int query = 0; query < 20; query++) {
            float *min = guarded(3, 12), *max = guarded(4, 12), box[6];
            random_box(box, world * 1.05f, query % 4 ? 10 : 50, grid);
            memcpy(min, box, 12);
            memcpy(max, query == 7 ? box : box + 3, 12); /* one is a point */

            memset(&seen, 0, sizeof seen);
            clean_box_query(&w, min, max, remember, &seen);

            /* Every ordered object that touches is required. An `always` one is
             * required where ordered objects on both sides, or the ends of the
             * list, leave contact possible; elsewhere it is optional. */
            int at = 0;
            for (int list = 0; list < 2; list++) {
                const Object *o = list ? still : moving;
                int n = list ? stills : movings, first = 0, last = n;
                for (int i = 0; i < n; i++) {
                    if (o[i].always)
                        continue;
                    float x0 = o[i].box[0], x1 = o[i].box[3];
                    if (list && (x0 + x1) * .5f < min[0] - widest)
                        first = i + 1;
                    if ((list ? (x0 + x1) * .5f - widest : x0) > max[0] && i < last)
                        last = i;
                }
                for (int i = 0; i < n; i++) {
                    int got = at < seen.count && seen.list[at] == list && seen.item[at] == o[i].item;
                    int touch = overlap(o[i].box, min, max);
                    if (got)
                        at++;
                    if (!touch)
                        CHECK(!got, "list %d, %d does not touch", list, i);
                    else if (!o[i].always || (i >= first && i < last))
                        CHECK(got, "list %d, %d missed", list, i);
                    touched += got;
                }
            }
            CHECK(at == seen.count, "wrong order or repeated: %d of %d", at, seen.count);

            if (seen.count) {
                first_seen = seen;
                int stop = 1 + below(seen.count);
                memset(&seen, 0, sizeof seen);
                seen.stop_after = stop;
                clean_box_query(&w, min, max, remember, &seen);
                CHECK(seen.count == stop &&
                          !memcmp(seen.item, first_seen.item, (size_t)stop * sizeof *seen.item),
                      "did not stop when asked");
            }
        }
    }
    CHECK(touched > 5000, "only %ld contacts tried", touched);
}

/* Lists replaced, moved and resized in the middle of a query. */
static void test_box_changes(void)
{
    enum { N = 40 };
    static Visits seen;
    uint8_t *block = guarded(0, 128 * 32);
    memset(block, 0, 128 * 32);
    /* Object k is one unit wide at x = k; all touch the query. */
    for (int k = 0; k < 128; k++) {
        float box[6] = {(float)k, 0, 0, (float)k + 1, 1, 1};
        memcpy(block + 32 * k, box, sizeof box);
    }
    for (int change = 1; change <= 2 * N; change++)
        for (int kind = 0; kind < 3; kind++) {
            /* 0: longer lists, 1: shorter lists, 2: empty lists. */
            int n = kind == 0 ? N + 15 : kind == 1 ? N - 10 : 0;
            uint32_t *a = guarded(1, N * 4), *b = guarded(2, N * 4);
            uint32_t *c = guarded(3, (size_t)n * 4), *d = guarded(4, (size_t)n * 4);
            for (int i = 0; i < N; i++)
                a[i] = b[i] = (uint32_t)(32 * i);
            for (int i = 0; i < n; i++)
                c[i] = d[i] = (uint32_t)(32 * (i + 64)); /* other objects */
            CleanWorld w = {block, 128 * 32 - 1, 0, 28, 1, {a, N}, {b, N}, .5f};
            memset(&seen, 0, sizeof seen);
            seen.w = &w;
            seen.change_at = change;
            seen.after = w;
            seen.after.moving = (CleanList){c, n};
            seen.after.still = (CleanList){d, n};
            clean_box_query(&w, (float[3]){-1, 0, 0}, (float[3]){500, 1, 1}, remember, &seen);
            /* What must come out, position by position. */
            int at = 0, wrong = 0;
            for (int list = 0; list < 2; list++)
                for (int i = 0; i < (at < change ? N : n); i++) {
                    uint32_t want = (uint32_t)(32 * (at < change ? i : i + 64));
                    wrong += at >= seen.count || seen.list[at] != list || seen.item[at] != want;
                    at++;
                }
            CHECK(!wrong && at == seen.count, "change at %d, kind %d: %d wrong, %d of %d", change,
                  kind, wrong, seen.count, at);
        }

    /* -0 and 0 are the same place. */
    float box[7] = {-1, -1, -1, -0.0f, 1, 1, 0};
    uint32_t item = 0xabcd0000u;
    CleanWorld w = {(const uint8_t *)box, 0xffff, 0, 24, 1, {&item, 1}, {&item, 1}, .5f};
    memset(&seen, 0, sizeof seen);
    clean_box_query(&w, (float[3]){0, 0, 0}, (float[3]){1, 1, 1}, remember, &seen);
    CHECK(seen.count == 2 && seen.item[0] == item && seen.item[1] == item, "contact at zero");
}

/* ---- 06 ------------------------------------------------------------------ */

static void test_take(void)
{
    static uint8_t want[3000], out[3000 + 32];
    for (int round = 0; round < 60000; round++) {
        uint32_t n = round < 2000 ? (uint32_t)(round % 40) : (uint32_t)below(round % 50 ? 24 : 3000);
        uint32_t from = (uint32_t)below(20), spare = (uint32_t)below(3), filled = from + n + spare;
        /* The filled part ends at the guard when nothing is spare. */
        uint8_t *buffer = guarded(0, filled);
        for (uint32_t i = 0; i < n; i++)
            buffer[from + i] = want[i] = (uint8_t)next();
        uint32_t shift = (uint32_t)below(8), at = from;
        memset(out, 0xa5, n + 32);
        int got = clean_take(out + 8 + shift, buffer, &at, filled, n);
        CHECK(got == 1 && at == from + n, "%u bytes: %d, at %u", (unsigned)n, got, (unsigned)at);
        CHECK(!memcmp(out + 8 + shift, want, n), "%u bytes: wrong copy", (unsigned)n);
        int spilled = 0;
        for (uint32_t i = 0; i < n + 32; i++)
            if (i < 8 + shift || i >= 8 + shift + n)
                spilled |= out[i] != 0xa5;
        CHECK(!spilled, "%u bytes: wrote outside", (unsigned)n);

        /* More than is left, up to sizes that wrap round. */
        uint32_t left = filled - at, ask[4] = {left + 1, left + 1000, 0u - at, 0xffffffffu};
        for (int k = 0; k < 4; k++) {
            uint32_t before = at;
            if (ask[k] <= left)
                continue;
            memset(out, 0xa5, 64);
            got = clean_take(out, buffer, &at, filled, ask[k]);
            CHECK(got == 0 && at == before, "%u of %u taken", (unsigned)ask[k], (unsigned)left);
            for (int i = 0; i < 64; i++)
                CHECK(out[i] == 0xa5, "wrote while refusing");
        }
    }
}

static void test_turned_box(void)
{
    /* Straight box: everything exact, so the border is exact too. */
    CleanTurnedBox straight = {{1, 2, 3}, {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, {1, .5f, 2}};
    for (int i = 0; i < 27; i++) {
        float p[3], beyond[3];
        int side[3] = {i % 3 - 1, i / 3 % 3 - 1, i / 9 - 1};
        for (int j = 0; j < 3; j++)
            p[j] = straight.centre[j] + (float)side[j] * straight.half[j];
        CHECK(clean_point_in_box(&straight, p) == 1, "border point %d", i);
        for (int j = 0; j < 3; j++) {
            memcpy(beyond, p, sizeof p);
            beyond[j] += side[j] < 0 ? -2.125f * straight.half[j] : 2.125f * straight.half[j];
            CHECK(clean_point_in_box(&straight, beyond) == 0, "beyond point %d, side %d", i, j);
        }
    }
    int seen[2] = {0, 0};
    for (int n = 0; n < 40000; n++) {
        CleanTurnedBox *b = guarded(0, sizeof *b);
        float *p = guarded(1, 12), q[4];
        double rows[3][3], most = -INFINITY;
        random_turn(q);
        turn_rows(rows, q);
        for (int k = 0; k < 3; k++) {
            b->centre[k] = uniform(-500, 500);
            b->half[k] = uniform(0, 10);
            for (int j = 0; j < 3; j++)
                b->axis[k][j] = (float)rows[k][j];
        }
        /* Placed along the axes, sometimes past just one side. */
        double c[3];
        for (int k = 0; k < 3; k++)
            c[k] = uniform(-1, 1) * b->half[k];
        if (n & 1) {
            int k = below(3);
            c[k] = (below(2) ? 1 : -1) * (b->half[k] + uniform(0, 3));
        }
        for (int j = 0; j < 3; j++)
            p[j] = (float)(b->centre[j] + c[0] * rows[0][j] + c[1] * rows[1][j] + c[2] * rows[2][j]);
        for (int k = 0; k < 3; k++) {
            double s = 0;
            for (int j = 0; j < 3; j++)
                s += ((double)p[j] - b->centre[j]) * b->axis[k][j];
            most = fmax(most, fabs(s) - b->half[k]);
        }
        if (fabs(most) < 1e-4)
            continue;
        int got = clean_point_in_box(b, p);
        CHECK(got == (most <= 0), "%d with excess %g", got, most);
        seen[got]++;
    }
    CHECK(seen[0] > 1000 && seen[1] > 1000, "one-sided: %d %d", seen[0], seen[1]);
}

int main(void)
{
    test_matrix_product();
    test_point_transform();
    test_sphere();
    test_box();
    test_turns();
    test_skeleton();
    test_tracks();
    test_track_zero();
    test_mixes();
    test_skin();
    test_normals();
    test_shadow();
    test_boxes();
    test_box_changes();
    test_take();
    test_turned_box();
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
