/* scar_speed.c - see scar_speed.h. */
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "scar_beside.h"
#include "scar_budget.h"
#include "scar_disc.h"
#include "scar_draw.h"
#include "scar_speed.h"

int scar_speed_window, scar_speed_split;

#define CAP 4096                                 /* frames kept per window (percentiles) */
#define BUDGET_US 33333u                         /* 30 frames per second */
static uint32_t us[CAP], n_us;
static double blank_win, blank_all, t_last, gfx_t0, gfx_win, gfx_all;
static uint64_t win_first, win_blanks, all_n, all_ok, all_us, win_us, win_n, win_ok;
static uint32_t all_hist[1001];                  /* tenths of ms, the last slot: 100 ms and more */

double hle_host_seconds(void);

#define CAMERA 0x8123B8u                         /* the game's camera in the world: x y z, floats */

static int cmp(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static void window_end(void)
{
    if (!win_n) return;
    qsort(us, n_us, sizeof us[0], cmp);
#define PCT(p) (us[(uint64_t)(n_us - 1) * (p) / 100] / 1000.0)
    LOG("SPEED game %.1f-%.1f s: frames %llu, blanks %llu, ms mean %.2f p50 %.2f p95 %.2f p99 %.2f max %.2f, within 33.3 ms %.1f%%",
        win_first / 59.94, hle_frame / 59.94, (unsigned long long)win_n, (unsigned long long)(hle_frame - win_blanks),
        win_us / 1000.0 / win_n, PCT(50), PCT(95), PCT(99), us[n_us - 1] / 1000.0, 100.0 * win_ok / win_n);
#undef PCT
    LOG(", at the blanks %.2f", blank_win * 1000.0 / win_n);
    float at[3];
    memcpy(at, hle_ram + CAMERA, sizeof at);
    LOG(", place %.0f %.0f %.0f", at[0], at[1], at[2]);      /* where the window ends: only windows of one place can be compared between builds */
    if (scar_speed_split) LOG(", graphics packets %.2f", gfx_win * 1000.0 / win_n);
    scar_budget_window();
    scar_disc_window();
    LOG("\n");
    scar_streets_line();
    n_us = 0;
    win_n = win_ok = win_us = 0;
    gfx_win = blank_win = 0;
}

/* what a frame that everybody notices was spent on: from the running counts of the parts, looked at once a frame */
#define NOTICED_US 100000u
static void stood_still(uint32_t d)
{
    static double old[6];
    static uint64_t made[2];
    static int told;
    double now[6];
    uint64_t m[2];
    scar_budget_spent(&now[0], &now[1]);
    now[2] = scar_disc_spent();
    scar_beside_spent(now + 3);
    scar_draw_work(&m[0], &m[1]);
    if (d > NOTICED_US && told++ < 100)
        LOG("STOP: %.0f ms before blank %llu: city %.0f, people %.0f, disc %.0f, the picture %.0f, waiting for it %.0f, copies %.0f; %u meshes and %u textures made\n", d / 1000.0, (unsigned long long)hle_frame,
            now[0] - old[0], now[1] - old[1], now[2] - old[2], now[3] - old[3], now[4] - old[4], now[5] - old[5], (unsigned)(m[0] - made[0]), (unsigned)(m[1] - made[1]));
    memcpy(old, now, sizeof old);
    memcpy(made, m, sizeof made);
}

void scar_speed_frame(void)
{
    if (!scar_speed_window) return;
    double t = hle_host_seconds();
    if (t_last > 0) {
        if (!win_n) win_first = win_blanks = hle_frame;
        uint32_t d = (uint32_t)((t - t_last) * 1e6 + 0.5);
        if (n_us < CAP) us[n_us++] = d;
        stood_still(d);
        win_n++; win_us += d; win_ok += d <= BUDGET_US;
        all_n++; all_us += d; all_ok += d <= BUDGET_US;
        all_hist[d / 100 < 1000 ? d / 100 : 1000]++;
        if (hle_frame - win_first >= (uint64_t)scar_speed_window * 60) window_end();
    }
    t_last = hle_host_seconds();                 /* the line above is not charged to the next frame */
}

void scar_speed_blank(double s) { if (scar_speed_window && t_last > 0) { blank_win += s; blank_all += s; } }
void scar_speed_gfx_begin(void) { if (scar_speed_split) gfx_t0 = hle_host_seconds(); }
void scar_speed_gfx_end(void)
{
    if (!scar_speed_split) return;
    double d = hle_host_seconds() - gfx_t0;
    gfx_win += d;
    gfx_all += d;
}

void scar_speed_report(void)
{
    if (!scar_speed_window || !all_n) return;
    window_end();
    double p[3] = {0, 0, 0};
    static const int want[3] = {50, 95, 99};
    uint64_t sum = 0;
    int k = 0;
    for (int i = 0; i <= 1000 && k < 3; i++) {
        sum += all_hist[i];
        while (k < 3 && sum * 100 >= all_n * (uint64_t)want[k]) p[k++] = (i + 1) / 10.0;
    }
    LOG("SPEED whole run: frames %llu, ms mean %.2f p50 <= %.1f p95 <= %.1f p99 <= %.1f, within 33.3 ms %.1f%%\n",
        (unsigned long long)all_n, all_us / 1000.0 / all_n, p[0], p[1], p[2], 100.0 * all_ok / all_n);
    LOG("SPEED whole run: at the blanks %.2f ms per frame\n", blank_all * 1000.0 / all_n);
    if (scar_speed_split) LOG("SPEED whole run: graphics packets %.2f ms per frame\n", gfx_all * 1000.0 / all_n);
}
