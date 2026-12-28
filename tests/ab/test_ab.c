/* Tests of src/scar_ab.c and src/scar_speed.c with a made-up clock: a frame whose real gain is known, on a road that gets heavier and with noise.
 *   gcc -Wall -Itests/ab -Isrc tests/ab/test_ab.c src/scar_ab.c src/scar_speed.c -lm -o test_ab && ./test_ab, then with each of: gain none loss alone light */
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "scar_ab.h"
#include "scar_speed.h"

uint64_t hle_frame;
uint8_t hle_ram[HLE_RAM_SIZE];
int hle_pack_iopc1_mode(void);
static double now;
static char last_line[1000];
double hle_host_seconds(void) { return now; }
int scar_draw_option(const char *n, const char *v) { (void)n; (void)v; return 1; }
int scar_budget_option(const char *n, const char *v) { (void)n; (void)v; return 1; }
void scar_budget_window(void) {}
void scar_disc_window(void) {}
void test_log(const char *f, ...) { va_list a; va_start(a, f); size_t n = strlen(last_line); if (n > 700) n = 0; vsnprintf(last_line + n, sizeof last_line - n, f, a); va_end(a); }

static int bad;
#define OK(c, ...) do { if (!(c)) { bad++; printf("FAILED: " __VA_ARGS__); printf("\n"); } } while (0)

/* minutes of play; gain in ms when the option is on; how much heavier the road gets a minute; returns the difference in the last line */
static double play(double minutes, double gain, double heavier, double base, int core_asks, double *err)
{
    const double end = now + minutes * 60, start = now;
    double d = 999;
    srand(1);
    while (now < end) {
        const int on = core_asks ? hle_pack_iopc1_mode() == 1 : 0;
        double ms = base + heavier * (now - start) / 60 + 6 * sin(now) + (rand() % 1000) / 200.0 - (on ? gain : 0);
        if (rand() % 900 == 0) ms += 800;                              /* a load */
        now += ms / 1000;
        hle_frame += 2;
        last_line[0] = 0;
        scar_ab_frame();
        const char *p = strstr(last_line, "difference ");
        if (p) sscanf(p, "difference %lf ms +- %lf", &d, err);
        if (strstr(last_line, "never asked")) d = -999;
    }
    return d;
}

int main(int argc, char **argv)
{
    double err = 0, d;
    OK(!scar_ab_option("--other", "1"), "an option of someone else was taken");
    if (argc > 1) {                                                     /* each case in a run of its own: the totals never go back to zero */
        scar_ab_option("--ab", "iop");
        if (!strcmp(argv[1], "gain")) { d = play(10, 1.5, 1, 45, 1, &err); OK(fabs(d + 1.5) < err + 0.2 && d + err < 0, "gain of 1.5: %+.2f +- %.2f", d, err); }
        if (!strcmp(argv[1], "none")) { d = play(10, 0, 3, 45, 1, &err); OK(fabs(d) < err + 0.2, "no gain, heavier road: %+.2f +- %.2f", d, err); }
        if (!strcmp(argv[1], "loss")) { d = play(10, -2, 0, 45, 1, &err); OK(fabs(d - 2) < err + 0.2, "loss of 2: %+.2f +- %.2f", d, err); }
        if (!strcmp(argv[1], "alone")) { d = play(2, 0, 0, 45, 0, &err); OK(d == -999, "--iopc1 1 missing: it said %+.2f", d); }
        if (!strcmp(argv[1], "light")) { d = play(4, 2, 0, 20, 1, &err); OK(d == 999, "light scenes were counted: %+.2f", d); }
        printf("%s: %+.2f +- %.2f ms\n", argv[1], d, err);
        return bad != 0;
    }
    /* scar_speed: 100 frames of 40 ms, 5 of them at the blanks */
    scar_speed_window = 2;
    now = 1;
    memcpy(hle_ram + 0x8123B8, (const float[3]){-1840.4f, 7.6f, -799.8f}, 12);
    for (int i = 0; i <= 100; i++) { scar_speed_blank(0.005); scar_speed_frame(); now += 0.040; hle_frame += 2; }
    OK(strstr(last_line, "ms mean 40.00") && strstr(last_line, "at the blanks 5.00") && strstr(last_line, "place -1840 8 -800"), "speed line: %s", last_line);
    printf("speed: %s\n", bad ? "FAILED" : "ok");
    return bad != 0;
}
