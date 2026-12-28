/* scar_engine.c - see scar_engine.h.
 *
 * hooks.def: HOOK(00645ea0, scar_swap_buffers)
 *
 * Written against the interfaces of PS2RC (SandstoneDev, PS2RC licence; the Vita tree by Handsome-B). iSetAlarm
 * follows the core's SetAlarm (hle/core/hle_syscall.c). */
#include "hle.h"
#include "scar_engine.h"
#include "scar_ab.h"
#include "scar_beside.h"
#include "scar_fiber.h"
#include "scar_draw.h"
#include "scar_p3d.h"
#include "scar_probe.h"
#include "scar_speed.h"

/* ------------------------------------------------------------------ VU0's window onto VU1's registers */
uint8_t scar_vu1_window[SCAR_VU1_WINDOW_BYTES] __attribute__((aligned(16)));

/* ------------------------------------------------------------------ code overlays
   Six MWo3 images (ids 6..11) share the window at 00845480. The engine loads them itself (00727a20 asks for the file,
   007279a0 -> 006eb240 clears the bss and runs the constructors), so nothing calls hle_overlay_loaded. The core can
   instead recognise the resident image by words of its contents, at every dispatch into the window; the words here are
   the image's own header (magic, id, load address, sizes), which stays in the window while the image is resident. */
#define OV_WINDOW 0x00845480u
#define OVERLAYS(X) \
    X(6, 30016, 4736, 0) X(7, 28096, 7168, 0) X(8, 31680, 6656, 0) X(9, 22976, 3840, 0) X(10, 25920, 3456, 0) \
    X(11, 26432, 4480, 0)
#define OV_DECL(id, text, data, bss) \
    rc_fn ov##id##_rc_lookup(uint32_t guest_addr); \
    static const RcOverlaySample ov##id##_header[] = { \
        {OV_WINDOW + 4, id}, {OV_WINDOW + 12, text}, {OV_WINDOW, 0x336F574Du}, {OV_WINDOW + 8, OV_WINDOW}, \
        {OV_WINDOW + 16, data} };
OVERLAYS(OV_DECL)
#define OV_ENTRY(id, text, data, bss) \
    {id, "ov" #id, OV_WINDOW, OV_WINDOW + 0x40 + text + data + bss, 5, 2, ov##id##_header, ov##id##_rc_lookup},
static const RcOverlayImage images[] = { OVERLAYS(OV_ENTRY) };

const RcOverlayImage *rc_overlay_image_table(int *n)
{
    *n = (int)(sizeof images / sizeof images[0]);
    return images;
}

/* ------------------------------------------------------------------ alarms set by interrupt handlers
   iSetAlarm (-254) and iReleaseAlarm (-255); the core has 252 / 253 and their negative forms. One shot, time in
   H-syncs, handler(id, time, arg). The engine's 1/5-tick handler 007625b0 re-arms itself with it. */
static uint64_t n_isetalarm, n_ireleasealarm;

static void sys_isetalarm(R5900Ctx *c)
{
    if ((int32_t)c->r[3].d[0] != -254) { rt_fatal(c, "syscall", (uint32_t)c->r[31].d[0], (uint32_t)c->r[3].d[0]); return; }
    hle_stat_syscalls++;
    n_isetalarm++;
    uint64_t hsync = EE_HZ / (hle_vblank_hz == 50 ? 15625u : 15734u);
    RET(hle_kernel_alarm_add(hle_vtime + (uint64_t)(ARG(0) & 0xFFFF) * hsync, (uint16_t)ARG(0), ARG(1), ARG(2),
                             (uint32_t)c->r[28].d[0]));
}

static void sys_ireleasealarm(R5900Ctx *c)
{
    if ((int32_t)c->r[3].d[0] != -255) { rt_fatal(c, "syscall", (uint32_t)c->r[31].d[0], (uint32_t)c->r[3].d[0]); return; }
    hle_stat_syscalls++;
    n_ireleasealarm++;
    RET(hle_alarm_cancel(SARG(0)));
}

/* ------------------------------------------------------------------ frame pacing
   The display's SwapBuffers. The engine runs unlocked: it waits for a vertical blank only when one is about to come.
   On the console the drawing itself takes time; here it takes none, so many frames would end within one field. The
   wait comes first, so the display registers change right after the blank. */
double hle_host_seconds(void);
unsigned scar_frame_min_fields = 1;
int scar_subtitles, scar_wide;
static uint64_t swap_last, n_swaps, n_swap_waits;

#if defined SCAR_TEST_SCRIPT || !defined __vita__
/* own PC only: SCAR_SCRIPT=file, lines "blank command": the game's own console runs the command at that blank (0x40c0e0: text, 0, 0, 0, -1), to
   look at places far into the game without playing up to them */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void script_test(R5900Ctx *c)
{
    static FILE *f;
    static int state;                                                 /* 0: not opened yet, 1: a line waits, 2: over */
    static unsigned long long at;
    static char line[400];
    if (!state) { const char *n = getenv("SCAR_SCRIPT"); f = n && *n ? fopen(n, "r") : NULL; state = 2; if (f) goto next; }
    if (state != 1 || hle_frame < at || hle_in_intr) return;
    if (!strcmp(line, "!shot")) scar_draw_shot();
    else if (!strncmp(line, "!hud ", 5)) {                             /* "!hud N OFFSET A B": a function of one of the parts of the screen, by its place in the table 0x782970 (27: the map) */
        const R5900Ctx keep = *c;
        unsigned n = 0, off = 148, a = 1, b = 1;
        sscanf(line + 5, "%u %u %u %u", &n, &off, &a, &b);
        c->r[29].d[0] = (c->r[29].w[0] - 512) & ~15u;
        c->r[4].d[0] = gw(0x81DFE8); c->r[5].d[0] = n;
        rc_dispatch(c, 0x480880);
        const uint32_t part = c->r[2].w[0];
        if (part) { c->r[4].d[0] = part; c->r[5].d[0] = a; c->r[6].d[0] = b; c->r[7].d[0] = 1; rc_dispatch(c, gw(gw(part) + off)); }
        LOG("SCRIPT: blank %llu: %s: %08x -> %08x, flags %02x\n", (unsigned long long)hle_frame, line, (unsigned)part, (unsigned)c->r[2].w[0], part ? hle_ram[part + 100] : 0);
        *c = keep;
    } else if (!strncmp(line, "!db ", 4)) {                            /* "!db ID VALUE": a number of the game's own table of what the screen shows (156 to 159: the counter of time: 2 runs, 1 down, whole, left) */
        const R5900Ctx keep = *c;
        unsigned id = 0, v = 0;
        sscanf(line + 4, "%u %u", &id, &v);
        c->r[29].d[0] = (c->r[29].w[0] - 512) & ~15u;
        rc_dispatch(c, 0x5C7CE0);
        c->r[4].d[0] = c->r[2].w[0]; c->r[5].d[0] = id; c->r[6].d[0] = v; c->r[7].d[0] = 0;
        rc_dispatch(c, 0x5C7B20);
        LOG("SCRIPT: blank %llu: %s\n", (unsigned long long)hle_frame, line);
        *c = keep;
    } else if (!strncmp(line, "!on ", 4)) {                            /* "!on G F": the game's function F on what its function G gives (3883d0 on 42e880: Rage) */
        const R5900Ctx keep = *c;
        unsigned g = 0, fn = 0;
        sscanf(line + 4, "%x %x", &g, &fn);
        c->r[29].d[0] = (c->r[29].w[0] - 512) & ~15u;
        rc_dispatch(c, g);
        const uint32_t thing = c->r[2].w[0];
        c->r[4].d[0] = thing;
        if (thing) rc_dispatch(c, fn);
        LOG("SCRIPT: blank %llu: %s: %08x -> %08x\n", (unsigned long long)hle_frame, line, (unsigned)thing, (unsigned)c->r[2].w[0]);
        *c = keep;
    } else {
        const R5900Ctx keep = *c;
        const uint32_t text = (c->r[29].w[0] - 1024) & ~15u & (HLE_RAM_SIZE - 1);
        memcpy(hle_ram + text, line, sizeof line); HLE_NOTE(hle_ram + text, sizeof line);
        c->r[29].d[0] = text - 256;
        c->r[4].d[0] = text; c->r[5].d[0] = c->r[6].d[0] = c->r[7].d[0] = 0; c->r[8].d[0] = ~0ull;
        rc_dispatch(c, 0x40C0E0);
        const uint32_t v = c->r[2].w[0] & (HLE_RAM_SIZE - 1);
        LOG("SCRIPT: blank %llu: %s -> \"%.100s\"\n", (unsigned long long)hle_frame, line, v > 0x100000 ? (const char *)hle_ram + v : "");
        *c = keep;
    }
next:
    state = 2;
    if (fscanf(f, "%llu %399[^\n]", &at, line) == 2) state = 1;
}
#endif
void GUEST_FN(scar_swap_buffers)(R5900Ctx *c);
static void pace(R5900Ctx *c)                                 /* the blanks a frame has to last */
{
    if (!n_swaps || hle_in_intr) return;
    const double t = scar_speed_window ? hle_host_seconds() : 0;
    while (hle_frame - swap_last < scar_frame_min_fields) {
        hle_safe_point(c, 100);
        if (hle_frame - swap_last >= scar_frame_min_fields) break;
        hle_wait_vsync();
        n_swap_waits++;
    }
    if (scar_speed_window) scar_speed_blank(hle_host_seconds() - t);
}
/* The counter of time (EHE_TIMER; the way out of the mansion). When it starts while Rage is on, all the parts of the screen are put away and the game drops
   the order to show it; after Rage each part comes back as it was before: no counter, and no time counted either. Such a counter gets its order again. */
static void timer_back(R5900Ctx *c)
{
    static uint32_t timer, look;
    if (hle_in_intr) return;
    if (!(look++ % 32)) {
        const uint32_t all = gw(0x81DFE8) & (HLE_RAM_SIZE - 1), from = all > 0x100000 ? gw(all + 8) : 0, to = from ? gw(all + 12) : 0;
        timer = 0;
        for (uint32_t a = from; a > 0x100000 && a < to && a < from + 400 && a < HLE_RAM_SIZE - 4; a += 4) {
            const uint32_t o = gw(a), n = o > 0x100000 && o < HLE_RAM_SIZE - 160 ? gw(o + 4) : 0;
            if (n > 0x100000 && n < HLE_RAM_SIZE - 16 && !strcmp((const char *)hle_ram + n, "EHE_TIMER")) timer = o;
        }
    }
    if (look % 8 || !timer || gw(timer) != 0x7EB4C0 || gw(timer + 0x94) || (hle_ram[timer + 100] & 12) != 4) return;      /* may be shown, is not */
    const R5900Ctx keep = *c;
    c->r[29].d[0] = (c->r[29].w[0] - 512) & ~15u;
    rc_dispatch(c, 0x5C7CE0);                                         /* the game's table of what the screen shows; 156: the counter, 2: runs */
    c->r[4].d[0] = c->r[2].w[0]; c->r[5].d[0] = 156; c->r[6].d[0] = 0;
    rc_dispatch(c, 0x5C76E0);
    const int runs = c->r[2].w[0] == 2;
    if (runs) { c->r[4].d[0] = timer; c->r[5].d[0] = 2; rc_dispatch(c, 0x481B50); }
    *c = keep;
    if (!runs) return;
    LOG("TIMER: shown again (blank %llu)\n", (unsigned long long)hle_frame);
}
static void game_side(R5900Ctx *c)                            /* what a frame's end does with the game's memory and its counts */
{
#if defined SCAR_TEST_SCRIPT || !defined __vita__
    script_test(c);
#endif
    swap_last = hle_frame;
    timer_back(c);
    if (scar_subtitles && hle_frame >= 240) { hle_ram[0x8096B0] = 1; HLE_NOTE(hle_ram + 0x8096B0, 1); scar_subtitles = 0; LOG("SUBTITLES: on\n"); }      /* once: the game may still change it */
    if (scar_wide && hle_frame >= 60 && !hle_in_intr) {               /* --native-wide 1: the game's own widescreen, by its own function (the script's Widescreen_Enable) */
        const uint32_t a = *(uint32_t *)(hle_ram + 0x809E08) & (HLE_RAM_SIZE - 1);
        if (a > 0x100000 && a < HLE_RAM_SIZE - 0x44 && !hle_ram[a + 0x40]) {
            const R5900Ctx keep = *c;
            c->r[4].d[0] = 1;
            rc_dispatch(c, 0x4F2420);
            *c = keep;
            LOG("WIDE: the game's widescreen is on (blank %llu)\n", (unsigned long long)hle_frame);
        }
    }
    n_swaps++;
    scar_speed_frame();
    scar_ab_frame();
    scar_probe_frame();
}
/* --beside: the picture's part, with the swap in it, runs beside the game. The game's own side of the frame's end is done here, before the next picture starts */
void scar_engine_between(R5900Ctx *c)
{
    pace(c);
    game_side(c);
}
HLE_FN(scar_swap_buffers)
{
    scar_beside_settle();                                     /* (--beside: a loading screen from the game's side: the picture goes first) */
    const int beside = scar_beside_inside();
    if (!beside) pace(c);
    GUEST_FN(scar_swap_buffers)(c);
    if (!beside) game_side(c);
    scar_p3d_frame();
    scar_draw_frame();
}

/* ------------------------------------------------------------------ boot / report */
void scar_engine_init(void)
{
    rt_syscall_table[254] = sys_isetalarm;
    rt_syscall_table[255] = sys_ireleasealarm;
    if (!HLE_BOUND(scar_swap_buffers)) LOG("scar_engine: scar_swap_buffers is not in hooks.def - frames are not paced\n");
    scar_fiber_init();
}

void scar_engine_report(void)
{
    LOG("scar engine: iSetAlarm %llu, iReleaseAlarm %llu, frames %llu (%llu waits for a vertical blank, %llu blanks)\n",
        (unsigned long long)n_isetalarm, (unsigned long long)n_ireleasealarm, (unsigned long long)n_swaps,
        (unsigned long long)n_swap_waits, (unsigned long long)hle_frame);
    scar_fiber_report();
}