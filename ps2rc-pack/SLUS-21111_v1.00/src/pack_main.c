/* pack_main.c - joins Scarface's modules to the PS2RC core: graphics (scar_gs / gif / vif / vu), IOP (scar_iop) and
 * engine (scar_engine). The graphics half follows tests/gfx/pack_glue_example.c.
 *
 * Options: --gfx 2|1|0        2 all (default); 1 no pixels drawn; 0 VU1 programs not run either (cost of the game alone)
 *                             (0 also drops texture uploads and VU1's input: a native renderer will not go through the GS model)
 *          --vu0c 0           VU0 programs in the interpreter; 2: both ways, compared; --vu0-dump DIR: images for tools/convert_vu0.py
 *          --draw-from N      pixels only from vertical blank N on (reaches a later scene faster)
 *          --gfx-from N      --gfx 0 until vertical blank N, 2 from there on (a late scene in seconds)
 *          --draw-window K    pixels only in the K blanks before each picture (0 = always)
 *          --fields N         vertical blanks a frame costs at least (1 default; 2 = 30 frames per second)
 *          --speed S          real time per frame in the log, a line per S seconds of game time (scar_speed.h)
 *          --speed-split 1    also the time of the graphics packets
 *          --ab NAME         an option switched on and off while the game runs, and the difference (scar_ab.c)
 *          --probe-pc A-B   measuring build: which functions the time goes to, in seconds of game time (scar_probe.h)
 *          --p3d-dump N       records Pure3D's draw calls of one frame (scar_p3d.h)
 *          --native 1         Pure3D's draws made natively instead of through the chips (scar_draw.h); goes with --gfx 0
 *          --frames DIR       write pictures there (.bmp), one every --frame-every N vertical blanks
 *
 * Written against the interfaces of PS2RC (SandstoneDev, PS2RC licence; the Vita tree by Handsome-B). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "scar_ab.h"
#include "scar_engine.h"
#include "scar_gif.h"
#include "scar_gs.h"
#include "scar_iop.h"
#include "scar_draw.h"
#include "scar_beside.h"
#include "scar_budget.h"
#include "scar_cores.h"
#include "scar_fast.h"
#include "scar_clean.h"
#include "scar_disc.h"
#include "scar_movie.h"
#include "scar_look.h"
#include "scar_gyro.h"
#include "scar_p3d.h"
#include "scar_probe.h"
#include "scar_speed.h"
#include "scar_vif.h"
#include "scar_vu.h"
#include "scar_vu0.h"

static ScarGs *gs;
static ScarGif gif;
static ScarVif vif[2];
static ScarVu vu[2];
static int gfx_level = 2;
static uint64_t draw_from, draw_window, gfx_from;
static uint64_t skipped_programs, skipped_prims;

/* ------------------------------------------------------------------ pictures */
#define PIC_CAP (1024u * 1024 * 3)
static uint8_t *pic;
static const char *frames_dir;
static uint64_t frame_every = 60, pics;

static int draw_now(void)                                         /* are the pixels of this moment wanted? */
{
    if (gfx_level < 2 || hle_frame < draw_from) return 0;
    return !draw_window || (frame_every - hle_frame % frame_every) % frame_every <= draw_window;
}

static int picture(int *w, int *h)
{
    ScarGsDisplay d;
    if (!pic && !(pic = malloc(PIC_CAP))) return 0;
#define P(o) hle_mem_read(NULL, 0x12000000u + (o), 8)
    d.pmode = P(0); d.smode2 = P(0x20); d.dispfb1 = P(0x70); d.display1 = P(0x80); d.dispfb2 = P(0x90);
    d.display2 = P(0xA0); d.bgcolor = P(0xE0);
#undef P
    return scar_gs_display(gs, &d, pic, PIC_CAP, w, h);
}

int hle_pack_display(const uint8_t **rgb, int *w, int *h)      /* the Vita's screen */
{
    if (!gs || gfx_level < 2 || !picture(w, h)) return 0;       /* speed test: no picture is built */
    *rgb = pic;
    return 1;
}

void hle_pack_vblank(void)
{
    int w, h;
    char path[512];
    scar_be_blank();
    if (gfx_from && hle_frame >= gfx_from) { gfx_from = 0; gfx_level = 2; }
    if (!frames_dir || !gs || hle_frame < draw_from || hle_frame % frame_every || !picture(&w, &h)) return;
    snprintf(path, sizeof path, "%s/f%06llu.bmp", frames_dir, (unsigned long long)hle_frame);
    if (scar_gs_write_bmp(path, pic, w, h)) { LOG("pack: cannot write %s\n", path); frames_dir = NULL; }
    else pics++;
}

/* L1 + R1 + SELECT: this scene to files, to be looked at on the PC */
void hle_pack_pad_filter(uint16_t *m, uint8_t sticks[4])
{
    static int held;
    const int now = (*m & 0x0C01) == 0x0C01;
    scar_gyro(m, sticks);
    if (now && !held) scar_draw_shot();
    held = now;
    if (now) *m &= (uint16_t)~0x0C01;
    static int asked;                                             /* L1 + R1 + START */
    const int ask = (*m & 0x0C08) == 0x0C08;
    if (ask && !asked) scar_probe_now();
    asked = ask;
    if (ask) *m &= (uint16_t)~0x0C08;
}

/* a run that ends by an error: the return addresses on the guest's stack (words that follow a JAL or a JALR), then its memory. The registers in the
   context may be old: the converted code keeps them in variables */
void hle_pack_fatal(R5900Ctx *c)
{
    const uint32_t sp = (uint32_t)c->r[29].d[0] & (HLE_RAM_SIZE - 1) & ~7u;
    uint32_t n = 0;
    for (uint32_t a = sp > 6144 ? sp - 6144 : 0; a < HLE_RAM_SIZE - 8 && a < sp + 6144 && n < 96; a += 8) {
        const uint32_t v = gw(a);
        if (v < 0x100008 || v > 0x780000 || v & 3 || gw(a + 4)) continue;
        const uint32_t w = gw(v - 8);
        if (w >> 26 == 3 || (w >> 26 == 0 && (w & 63) == 9)) { LOG("FATAL stack %08x%s: returns to %08x\n", (unsigned)a, a < sp ? " (below sp)" : "", (unsigned)v); n++; }
    }
    char name[80];
    snprintf(name, sizeof name, SCAR_SHOT_DIR "fatal-%06llu-memory.bin", (unsigned long long)hle_frame);     /* (a name of its own: an old one stayed as it was on the Vita) */
    scar_draw_memory(name);
    LOG("FATAL: the memory is in %s\n", name);
}

extern int hle_x_set(const char *name, int val);          /* hle_fast.c */
int hle_pack_host_arg(int argc, char **argv, int *i)
{
    if (*i + 1 >= argc) return 0;
    if (!strcmp(argv[*i], "--frames")) { frames_dir = argv[++*i]; return 1; }
    if (!strcmp(argv[*i], "--frame-every")) { frame_every = strtoull(argv[++*i], 0, 10); if (!frame_every) frame_every = 1; return 1; }
    if (!strcmp(argv[*i], "--draw-window")) { draw_window = strtoull(argv[++*i], 0, 10); return 1; }
    if (!strcmp(argv[*i], "--gfx-from")) { gfx_from = strtoull(argv[++*i], 0, 10); gfx_level = 0; return 1; }
    if (!strcmp(argv[*i], "--draw-from")) { draw_from = strtoull(argv[++*i], 0, 10); return 1; }
    if (!strcmp(argv[*i], "--fields")) { scar_frame_min_fields = (unsigned)atoi(argv[++*i]); return 1; }
    if (!strcmp(argv[*i], "--subtitles")) { scar_subtitles = atoi(argv[++*i]); return 1; }
    if (!strcmp(argv[*i], "--native-wide")) { scar_wide = atoi(argv[++*i]); return 1; }
    if (!strcmp(argv[*i], "--speed")) { scar_speed_window = atoi(argv[++*i]); return 1; }
    if (!strcmp(argv[*i], "--speed-split")) { scar_speed_split = atoi(argv[++*i]); return 1; }
    if (!strcmp(argv[*i], "--vu0c")) { scar_vu0_mode = atoi(argv[++*i]); return 1; }
    if (!strcmp(argv[*i], "--vu0-dump")) { scar_vu0_dump = argv[++*i]; return 1; }
    if (scar_probe_option(argv[*i], argv[*i + 1])) { ++*i; return 1; }
    scar_fast_look(argv[*i], argv[*i + 1]);
    if (scar_p3d_option(argv[*i], argv[*i + 1])) { ++*i; return 1; }
    if (scar_disc_option(argv[*i], argv[*i + 1])) { ++*i; return 1; }
    if (scar_movie_option(argv[*i], argv[*i + 1])) { ++*i; return 1; }
    if (scar_look_option(argv[*i], argv[*i + 1])) { ++*i; return 1; }
    if (scar_gyro_option(argv[*i], argv[*i + 1])) { ++*i; return 1; }
    if (scar_fast_option(argv[*i], argv[*i + 1])) { ++*i; return 1; }
    if (scar_clean_option(argv[*i], argv[*i + 1])) { ++*i; return 1; }
    if (scar_cores_option(argv[*i], argv[*i + 1])) { ++*i; return 1; }
    if (scar_budget_option(argv[*i], argv[*i + 1])) { ++*i; return 1; }
    if (scar_ab_option(argv[*i], argv[*i + 1])) { ++*i; return 1; }
    if (scar_beside_option(argv[*i], argv[*i + 1])) { ++*i; return 1; }
    if (scar_draw_option(argv[*i], argv[*i + 1])) { ++*i; return 1; }
    if (!strncmp(argv[*i], "--x_", 4)) { hle_x_set(argv[*i] + 4, atoi(argv[*i + 1])); ++*i; return 1; }     /* the core's own switches, --x_dispatch 0: on the Vita args.txt has no other way to them */
    if (!strcmp(argv[*i], "--gfx")) { gfx_level = atoi(argv[++*i]); return 1; }
    return 0;
}

/* ------------------------------------------------------------------ between the graphics units */
static void vu1_window_in(void)
{
    for (uint32_t o = 0, v; o < SCAR_VU1_WINDOW_BYTES; o += 4) { memcpy(&v, scar_vu1_window + o, 4); scar_vu_window_write(&vu[1], o, v); }
}
static void vu1_window_out(void)
{
    for (uint32_t o = 0, v; o < SCAR_VU1_WINDOW_BYTES; o += 4) { v = scar_vu_window_read(&vu[1], o); memcpy(scar_vu1_window + o, &v, 4); }
}

static void on_kick(void *u, ScarVu *v, uint32_t qw) { (void)u; scar_gif_path1(&gif, v->mem, 1024, qw); }
static void on_direct(void *u, const uint8_t *d, uint32_t nq) { (void)u; scar_gif_feed(&gif, 2, d, nq); }
static void on_mask3(void *u, int on) { (void)u; scar_gif_mask3(&gif, 0, on); }
static void on_micro(void *u, uint32_t a, uint32_t n) { (void)u; (void)a; (void)n; scar_vu0_micro_written(); }
static void on_irq(void *u, ScarVif *v) { (void)u; hle_intc_raise(4 + v->unit); }
static void on_mscal(void *u, ScarVif *f, int addr)
{
    ScarVu *v = &vu[f->unit];
    (void)u;
    if (f->unit && gfx_level < 1) { skipped_programs++; return; }
    v->top = f->top;
    v->itop = f->itop;
    if (f->unit) vu1_window_in();
    else if (hle_cur) v->r = (ScarVuRegs *)&hle_cur->c.vu0;      /* VU0's registers live in the EE context */
#ifdef SCAR_TEST_SCRIPT
    /* SCAR_VUDUMP=N with SCAR_PRIMS: VU1's program, memory before and after, of the first N runs that made such a primitive */
    extern int scar_vu_hit;
    static uint8_t was[0x4000];
    static ScarVuRegs regs;
    static int saved, tpc;
    const int lim = f->unit && getenv("SCAR_VUDUMP") ? atoi(getenv("SCAR_VUDUMP")) : 0;
    if (lim) { memcpy(was, v->mem, sizeof was); regs = *v->r; tpc = (int)v->r->vi[VUR_TPC]; scar_vu_hit = 0; }
#endif
    scar_vu_run(v, addr);
#ifdef SCAR_TEST_SCRIPT
    if (lim && getenv("SCAR_VUWANT")) {                          /* .. or, with this number (hex) at the start of a row of the memory before */
        const uint32_t want = strtoul(getenv("SCAR_VUWANT"), NULL, 16);
        scar_vu_hit = 0;
        for (int a = 0; a < 0x4000; a += 16) if (!memcmp(was + a, &want, 4)) scar_vu_hit = 1;
    }
    if (lim && getenv("SCAR_VUCALL")) {                          /* .. or one that goes to this address (hex) of the material's program: rows 19 on, w */
        const uint32_t want = strtoul(getenv("SCAR_VUCALL"), NULL, 16);
        scar_vu_hit = 0;
        for (int a = 19; a < 32; a++) if (!memcmp(was + 16 * a + 12, &want, 4)) scar_vu_hit = 1;
    }
    if (lim && getenv("SCAR_VUFROM") && hle_frame < strtoul(getenv("SCAR_VUFROM"), NULL, 10)) scar_vu_hit = 0;      /* from this blank on */
    if (lim && scar_vu_hit && saved < lim) {
        char nm[64];
        snprintf(nm, sizeof nm, "vu-%d-%x-%x", saved++, addr, tpc);
        FILE *o = fopen(nm, "wb");
        fwrite(v->micro, 1, 0x4000, o); fwrite(was, 1, 0x4000, o); fwrite(v->mem, 1, 0x4000, o); fwrite(&regs, 1, sizeof regs, o); fwrite(&v->top, 1, 4, o); fclose(o);
    }
#endif
    if (f->unit) vu1_window_out();
}
static void maybe_draw(void *u, ScarGs *g, const ScarGsState *st, const ScarGsVertex *v, int nv)
{
    if (draw_now()) scar_gs_soft_draw(u, g, st, v, nv);
    else skipped_prims++;
}
static void on_gs_event(void *u, int what)                       /* SIGNAL / FINISH: CSR is set already */
{
    (void)u;
    if (what == SCAR_GS_EV_SIGNAL) hle_mem_write(NULL, 0x12001080u, 8, gs->siglblid);
    if (!((uint32_t)hle_mem_read(NULL, 0x12001010u, 4) >> 8 & (uint32_t)what)) hle_intc_raise(0);
}

#ifdef SCAR_BESIDE
void scar_beside_gs(int side) { gs->csr = &hle_gs_csr_of[side]; }
#endif
static void gfx_init(void)
{
    uint8_t *vm = rt_vu0_mem - 0x4000;                           /* the core's VU memories: VU0 / VU1, micro then data */
    scar_gfx_logf = hle_logf;
    gs = scar_gs_create();
    if (!gs) hle_die(NULL, "no memory for the GS model");
    gs->csr = &hle_gs_csr;
    gs->event = on_gs_event;
    if (gfx_level < 2 || draw_from || draw_window || gfx_from) gs->be.draw = maybe_draw;
    scar_gif_init(&gif, gs);
    scar_vu_init(&vu[0], 0, vm, 0x1000, vm + 0x4000, 0x1000);
    scar_vu_init(&vu[1], 1, vm + 0x8000, 0x4000, vm + 0xC000, 0x4000);
    vu[0].vu1 = &vu[1];
    vu[1].xgkick = on_kick;
    scar_vif_init(&vif[0], 0, vm, 0x1000, vm + 0x4000, 0x1000);
    scar_vif_init(&vif[1], 1, vm + 0x8000, 0x4000, vm + 0xC000, 0x4000);
    for (int i = 0; i < 2; i++) { vif[i].mscal = on_mscal; vif[i].irq = on_irq; }
    vif[0].micro_written = on_micro;
    gs->no_uploads = vif[1].discard = gfx_level < 1 && !gfx_from;       /* the later picture needs what was sent before */
    vif[1].direct = on_direct;
    vif[1].mask3 = on_mask3;
}

/* ------------------------------------------------------------------ the core's callbacks */
void hle_pack_gfx(int ch, const uint8_t *tag, const uint8_t *data, uint32_t n)
{
    scar_speed_gfx_begin();
    if (ch == 2) { if (data) scar_gif_feed(&gif, 3, data, n); }
    else {
        if (tag) scar_vif_dma(&vif[ch], tag + 8, 2);
        if (data) scar_vif_dma(&vif[ch], data, 4 * n);
    }
    scar_speed_gfx_end();
}
int hle_pack_gfx_held(int ch) { return vif[ch].stalled; }
int hle_pack_gfx_read(int ch, uint8_t *dst, uint32_t n) { (void)ch; return scar_gs_read_fifo(gs, dst, 16u * n) > 0; }
int hle_pack_gfx_reg(int write, uint32_t off, uint32_t *v)
{
    if (off >= 0x3800) {                                         /* VIF0 at 0x3800, VIF1 at 0x3C00 */
        ScarVif *f = &vif[off >> 10 & 1];
        if (write) scar_vif_reg_write(f, off & 0x3FF, *v);
        else *v = scar_vif_reg_read(f, off & 0x3FF);
        return 1;
    }
    if (write && off == 0x3000 && (*v & 1)) { scar_gif_reset(&gif); return 1; }
    if (write && off == 0x3010) { scar_gif_mask3(&gif, 1, *v & 1); return 1; }
    if (!write && off == 0x3020) { *v = scar_gif_stat(&gif); return 1; }
    return 0;
}
static void vu0_interpret(R5900Ctx *c, uint32_t addr)
{
    vu[0].r = (ScarVuRegs *)&c->vu0;
    vu[0].itop = vif[0].itop;
    vu1_window_in();
    scar_vu_run(&vu[0], (int)(addr / 8));
    vu1_window_out();
}

/* --vu0c 2: every call runs both ways on the same input; the interpreter's result is kept */
static uint64_t cmp_calls, cmp_bad, cmp_flags, cmp_none;
static void vu0_compare(R5900Ctx *c, uint32_t addr)
{
    static ScarVuRegs in, a;
    static uint8_t min[4096], ma[4096];
    ScarVuRegs *r = (ScarVuRegs *)&c->vu0;
    in = *r;
    memcpy(min, rt_vu0_mem, 4096);
    if (!scar_vu0_run(c, addr, vif[0].itop)) { cmp_none++; vu0_interpret(c, addr); return; }
    a = *r;
    memcpy(ma, rt_vu0_mem, 4096);
    *r = in;
    memcpy(rt_vu0_mem, min, 4096);
    vu0_interpret(c, addr);
    cmp_calls++;
    int bad = memcmp(ma, rt_vu0_mem, 4096) ? 1000 : 0;
    for (int i = 1; i < 32 && !bad; i++) if (memcmp(a.vf[i], r->vf[i], 16)) bad = i;
    if (!bad && memcmp(a.acc, r->acc, 16)) bad = 100;
    for (int i = 1; i < 16 && !bad; i++) if ((a.vi[i] ^ r->vi[i]) & 0xFFFF) bad = 200 + i;
    if (!bad && a.vi[VUR_Q] != r->vi[VUR_Q]) bad = 300;
    if (bad && cmp_bad++ < 10) LOG("vu0 compare: program %x differs (%d: 1-31 VF, 100 ACC, 201-215 VI, 300 Q, 1000 memory)\n", (unsigned)addr, bad);
    if (a.vi[VUR_MAC] != r->vi[VUR_MAC] || a.vi[VUR_CLIP] != r->vi[VUR_CLIP]) {
        if (!cmp_flags++) LOG("vu0 compare: program %x flags: MAC %x / %x, clip %x / %x\n", (unsigned)addr, a.vi[VUR_MAC], r->vi[VUR_MAC], a.vi[VUR_CLIP], r->vi[VUR_CLIP]);
    }
}

void hle_pack_vcallms(R5900Ctx *c, uint32_t pc, uint32_t addr)
{
    (void)pc;
    hle_stat_vcallms_hle++;
    if (scar_vu0_mode == 2) { vu0_compare(c, addr); return; }
    if (!scar_vu0_run(c, addr, vif[0].itop)) vu0_interpret(c, addr);
}

/* Vita: options before those of args.txt. The game keeps data (VU0's micro programs) inside its code range, so that range
   must be loaded: with the core's default layout every VU0 program runs away */
const char *hle_pack_default_args(void) { return "--full-layout"; }

void hle_pack_boot_init(void)
{
    gfx_init();
    scar_engine_init();
    hle_set_vcallms_mode(VCALLMS_HLE);                           /* VU0 programs run on scar_vu */
    if (gfx_level < 2) LOG("pack: --gfx %d: the picture is NOT drawn\n", gfx_level);
}
void hle_pack_report(void)
{
    scar_probe_report();
    if (!gs) return;
    LOG("pack: --gfx %d, VU1 programs not run %llu, primitives not drawn %llu, pictures %llu\n", gfx_level,
        (unsigned long long)skipped_programs, (unsigned long long)skipped_prims, (unsigned long long)pics);
    scar_gs_report(gs);
    scar_gif_report(&gif);
    for (int i = 0; i < 2; i++) { scar_vif_report(&vif[i]); scar_vu_report(&vu[i]); }
    scar_engine_report();
    scar_vu0_report();
    if (cmp_calls) LOG("vu0 compare: %llu calls both ways, %llu differ, %llu differ in flags, %llu not translated\n", (unsigned long long)cmp_calls,
                       (unsigned long long)cmp_bad, (unsigned long long)cmp_flags, (unsigned long long)cmp_none);
    scar_speed_report();
    scar_ab_report();
    scar_beside_report();
    scar_draw_report();
    scar_fast_report();
    scar_clean_report();
    scar_disc_report();
}
void hle_pack_iop_init(void) { scar_iop_init(); }
void hle_pack_iop_report(void) { scar_iop_report(); }
