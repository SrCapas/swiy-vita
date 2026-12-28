/* scar_gyro.c as the Vita has it, with a console that turns as told here */
#define __vita__
#include "../../src/scar_gyro.c"
#undef __vita__
static float turn_y;
static int64_t now_us = 1000000;
static int shown_n = -1, shown_of, bad;
int sceMotionStartSampling(void) { return 0; }
int sceMotionStopSampling(void) { return 0; }
int sceMotionGetState(SceMotionState *s) { memset(s, 0, sizeof *s); s->angularVelocity.y = turn_y; return 0; }
SceInt64 sceKernelGetProcessTimeWide(void) { return now_us; }
void scar_draw_level(int n, int of) { shown_n = n; shown_of = of; }
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); bad = 1; } } while (0)

static int step(uint16_t *m, float y)                                 /* one 60th of a second: where the stick ends up */
{
    uint8_t s[4] = {128, 128, 128, 128};
    turn_y = y;
    now_us += 16667;
    scar_gyro(m, s);
    return s[0] - 128;
}
static void press(uint16_t with) { uint16_t m = with; step(&m, 0); CHECK(!m); m = 0; step(&m, 0); }

int main(void)
{
    uint16_t m = 0;
    remove(FILE_NAME);
    CHECK(step(&m, 1) == 0 && speed == 200);                          /* off from the factory */
    m = 0x0C20; step(&m, 0); CHECK(m == 0x0C20);                      /* off: L + R + right is the game's */
    m = 0; step(&m, 0);
    press(0x0C10);
    CHECK(on == 1 && shown_n == 3 && shown_of == 5);
    CHECK(step(&m, 0) == 0 && step(&m, 0.02f) == 0);                  /* a hand that trembles */
    CHECK(step(&m, 0.05f) <= -24);                                    /* a small turn leaves the game's dead zone */
    const int normal = -step(&m, 0.4f);
    speed = 100;
    const int old = -step(&m, 0.4f);
    speed = NORMAL;
    printf("0.4 rad/s: %d of 127 (before: %d)\n", normal, old);
    CHECK(normal > old && (normal - 24) > 1.8f * (old - 24) && normal < 127);
    for (int k = 0; k < 12; k++) CHECK(step(&m, 3) == -128);          /* a fast one: the end of the stick, .. */
    int after = 0;
    while (after < 60 && step(&m, 0)) after++;
    printf("a fast turn goes on for %d frames\n", after);
    CHECK(after >= 3 && after <= 8);                                  /* .. a tenth of a second more, then still */
    for (int k = 0; k < 5; k++) step(&m, 3);
    CHECK(step(&m, -0.4f) > 0);                                       /* turned back: at once */
    for (int k = 0; k < 9; k++) press(0x0C20);
    CHECK(speed == 400 && shown_n == 5);
    for (int k = 0; k < 9; k++) press(0x0C80);
    CHECK(speed == 100 && shown_n == 1);
    press(0x0C20);
    CHECK(speed == 150);
    looked = 0; speed = 0; on = -1; step(&m, 0);
    CHECK(speed == 150 && on == 1);                                   /* remembered */
    FILE *f = fopen(FILE_NAME, "w"); fputs("1\n", f); fclose(f);      /* the file of an older version */
    looked = 0; speed = 0; on = -1; step(&m, 0);
    CHECK(speed == 200 && on == 1);
    press(0x0C10); CHECK(on == 1 && shown_n == 4);                    /* up again: more, not off (on the console it was only ever seen at 3) */
    press(0x0C10); press(0x0C10); CHECK(on == 1 && shown_n == 5 && speed == 400);
    press(0x0C40); CHECK(on == 1 && shown_n == 4);
    for (int k = 0; k < 3; k++) press(0x0C40);
    CHECK(on == 1 && shown_n == 1);
    m = 0x0C01; step(&m, 0); CHECK(m == 0x0C01);                      /* the technical picture's buttons pass */
    press(0x0C40);                                                    /* down from the first step: off */
    m = 0x0C40; step(&m, 0); CHECK(m == 0x0C40);                      /* and then it is the game's */
    m = 0; step(&m, 0);
    CHECK(on == 0 && shown_n == 0 && step(&m, 2) == 0);
    remove(FILE_NAME);
    puts(bad ? "test_gyro: FAILED" : "test_gyro: ok");
    return bad;
}
