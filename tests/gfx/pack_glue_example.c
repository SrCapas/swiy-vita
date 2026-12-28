/* pack_glue_example.c - how pack_main.c connects scar_gs / gif / vif / vu to the PS2RC core (with core-edits/graphics.json
 * applied). Compiled and run by tests/gfx/run_tests.ps1 together with the core's hle_mmio.c. */
#include <string.h>
#include "hle.h"
#include "../../src/scar_gs.h"
#include "../../src/scar_gif.h"
#include "../../src/scar_vif.h"
#include "../../src/scar_vu.h"

ScarGs *gfx_gs;
ScarGif gfx_gif;
ScarVif gfx_vif[2];
ScarVu gfx_vu[2];
/* scar_engine.h's view of VU1's registers for VU0 / EE macro code; NULL: none */
uint8_t *gfx_vu1_window;

static void vu1_window_in(void)
{
    if (!gfx_vu1_window) return;
    for (uint32_t o = 0, v; o < 0x400; o += 4) { memcpy(&v, gfx_vu1_window + o, 4); scar_vu_window_write(&gfx_vu[1], o, v); }
}
static void vu1_window_out(void)
{
    if (!gfx_vu1_window) return;
    for (uint32_t o = 0, v; o < 0x400; o += 4) { v = scar_vu_window_read(&gfx_vu[1], o); memcpy(gfx_vu1_window + o, &v, 4); }
}

static void on_kick(void *u, ScarVu *vu, uint32_t qw) { (void)u; scar_gif_path1(&gfx_gif, vu->mem, 1024, qw); }
static void on_direct(void *u, const uint8_t *d, uint32_t nq) { (void)u; scar_gif_feed(&gfx_gif, 2, d, nq); }
static void on_mask3(void *u, int on) { (void)u; scar_gif_mask3(&gfx_gif, 0, on); }
static void on_irq(void *u, ScarVif *v) { (void)u; hle_intc_raise(4 + v->unit); }
static void on_mscal(void *u, ScarVif *v, int addr)
{
    (void)u;
    ScarVu *vu = &gfx_vu[v->unit];
    vu->top = v->top;
    vu->itop = v->itop;
    if (v->unit) vu1_window_in();
    else if (hle_cur) vu->r = (ScarVuRegs *)&hle_cur->c.vu0;       /* VU0's registers live in the EE context */
    scar_vu_run(vu, addr);
    if (v->unit) vu1_window_out();
}
static void on_gs_event(void *u, int what)            /* SIGNAL / FINISH: CSR is set already (gs->csr) */
{
    (void)u;
    if (what == SCAR_GS_EV_SIGNAL) hle_mem_write(NULL, 0x12001080u, 8, gfx_gs->siglblid);
    uint32_t imr = (uint32_t)hle_mem_read(NULL, 0x12001010u, 4);
    if (!(imr >> 8 & (uint32_t)what)) hle_intc_raise(0);
}

/* from hle_pack_boot_init (after hle_mmio_init: rt_vu0_mem is the core's VU memory + 0x4000) */
void gfx_glue_init(void)
{
    uint8_t *vm = rt_vu0_mem - 0x4000;
    scar_gfx_logf = hle_logf;
    gfx_gs = scar_gs_create();
    if (!gfx_gs) hle_die(NULL, "no memory for the GS model");
    gfx_gs->csr = &hle_gs_csr;
    gfx_gs->event = on_gs_event;
    scar_gif_init(&gfx_gif, gfx_gs);
    scar_vu_init(&gfx_vu[0], 0, vm, 0x1000, vm + 0x4000, 0x1000);
    scar_vu_init(&gfx_vu[1], 1, vm + 0x8000, 0x4000, vm + 0xC000, 0x4000);
    gfx_vu[0].vu1 = &gfx_vu[1];
    gfx_vu[1].xgkick = on_kick;
    scar_vif_init(&gfx_vif[0], 0, vm, 0x1000, vm + 0x4000, 0x1000);
    scar_vif_init(&gfx_vif[1], 1, vm + 0x8000, 0x4000, vm + 0xC000, 0x4000);
    for (int i = 0; i < 2; i++) {
        gfx_vif[i].mscal = on_mscal;
        gfx_vif[i].irq = on_irq;
    }
    gfx_vif[1].direct = on_direct;
    gfx_vif[1].mask3 = on_mask3;
}

/* the core's callbacks */
void hle_pack_gfx(int ch, const uint8_t *tag, const uint8_t *data, uint32_t n)
{
    if (ch == 2) { if (data) scar_gif_feed(&gfx_gif, 3, data, n); return; }
    if (tag) scar_vif_dma(&gfx_vif[ch], tag + 8, 2);
    if (data) scar_vif_dma(&gfx_vif[ch], data, 4 * n);
}
int hle_pack_gfx_held(int ch) { return gfx_vif[ch].stalled; }
int hle_pack_gfx_read(int ch, uint8_t *dst, uint32_t n)
{
    (void)ch;
    return scar_gs_read_fifo(gfx_gs, dst, 16u * n) > 0;
}
int hle_pack_gfx_reg(int write, uint32_t off, uint32_t *v)
{
    if (off >= 0x3800) {                              /* VIF0 at 0x3800, VIF1 at 0x3C00 */
        ScarVif *f = &gfx_vif[off >> 10 & 1];
        if (write) scar_vif_reg_write(f, off & 0x3FF, *v);
        else *v = scar_vif_reg_read(f, off & 0x3FF);
        return 1;
    }
    if (write && off == 0x3000 && (*v & 1)) { scar_gif_reset(&gfx_gif); return 1; }
    if (write && off == 0x3010) { scar_gif_mask3(&gfx_gif, 1, *v & 1); return 1; }
    if (!write && off == 0x3020) { *v = scar_gif_stat(&gfx_gif); return 1; }
    return 0;
}
void hle_pack_vcallms(R5900Ctx *c, uint32_t pc, uint32_t addr)
{
    (void)pc;
    gfx_vu[0].r = (ScarVuRegs *)&c->vu0;
    gfx_vu[0].itop = gfx_vif[0].itop;
    if (gfx_vu1_window) vu1_window_in();
    scar_vu_run(&gfx_vu[0], (int)(addr / 8));
    if (gfx_vu1_window) vu1_window_out();
}
/* the picture as the CRTC would show it now */
int gfx_glue_display(uint8_t *rgb, size_t cap, int *w, int *h)
{
    ScarGsDisplay d;
#define P(o) hle_mem_read(NULL, 0x12000000u + (o), 8)
    d.pmode = P(0); d.smode2 = P(0x20); d.dispfb1 = P(0x70); d.display1 = P(0x80); d.dispfb2 = P(0x90);
    d.display2 = P(0xA0); d.bgcolor = P(0xE0);
    return scar_gs_display(gfx_gs, &d, rgb, cap, w, h);
}
void gfx_glue_report(void)
{
    scar_gs_report(gfx_gs);
    scar_gif_report(&gfx_gif);
    for (int i = 0; i < 2; i++) { scar_vif_report(&gfx_vif[i]); scar_vu_report(&gfx_vu[i]); }
}
