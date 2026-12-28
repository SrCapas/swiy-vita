/* test_core_dma.c - the PS2RC core's own hle_mmio.c (with core-edits/graphics.json), pack_glue_example.c and the four
 * modules together: a VIF1 chain stopped by an interrupt bit, the handler's GIF list on channel 2, FBRST.STC, the rest. */
#include <stdarg.h>
#include <stdlib.h>
#include "hle.h"
#include "hle_prof.h"
#include "../../src/scar_gs.h"
#include "../../src/scar_vif.h"
#include "../../src/scar_vu.h"

/* what hle_mmio.c needs from the rest of the core */
static uint8_t ram[HLE_RAM_SIZE] __attribute__((aligned(64)));
static uint8_t spr[HLE_SPR_SIZE] __attribute__((aligned(64)));
uint8_t *hle_ram = ram, *hle_spr = spr, *rt_vu0_mem;
uint32_t hle_ram_end = HLE_RAM_SIZE, hle_intc_stat, hle_intc_mask, hle_dmac_stat;
uint64_t hle_vtime, hle_stat_mmio;
int hle_verbose, hle_in_intr;
HleThread *hle_cur;
int (*rt_cpcond0_hook)(R5900Ctx *);
void (*hle_ram_written_hook)(uint32_t, uint32_t), (*hle_ram_writing_hook)(uint32_t, uint32_t);
int hle_x_dma = 1;
int hle_x_opt(const char *n, int d) { (void)n; return d; }
void *hle_plat_big_alloc(size_t n) { return calloc(1, n); }
void hle_plat_note_mmio(void *ra, uint32_t a) { (void)ra; (void)a; }
void hle_deliver_interrupts(void) {}
void hle_safe_point(R5900Ctx *c, uint64_t n) { (void)c; hle_vtime += n; }
void hle_logf(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); }
void hle_die(R5900Ctx *c, const char *f, ...) { (void)c; puts(f); exit(2); }
volatile int hle_pz_on;
volatile uint16_t hle_pz_game;
void hle_pz_scope_start(hle_pz_scope *s) { (void)s; }
void hle_pz_scope_stop(hle_pz_scope *s) { (void)s; }
static int intc[16], dmac[10];
void hle_intc_raise(int c) { intc[c]++; hle_intc_stat |= 1u << c; }
void hle_dmac_raise(int c) { dmac[c]++; hle_dmac_stat |= 1u << c; }
extern ScarGs *gfx_gs;
extern ScarVif gfx_vif[2];
extern ScarVu gfx_vu[2];
void hle_mem_write128(R5900Ctx *c, uint32_t a, const R5900Reg128 *s);   /* only the generated code declares it */
void gfx_glue_init(void);
void gfx_glue_report(void);

static int fails;
#define EQ(a, b) do { unsigned long long x_ = (a), y_ = (b); if (x_ != y_) { fails++; printf("FAIL line %d %s: %llx, expected %llx\n", __LINE__, #a, x_, y_); } } while (0)
static void w32(uint32_t a, uint32_t v) { hle_mem_write(NULL, a, 4, v); }
static uint32_t r32(uint32_t a) { return (uint32_t)hle_mem_read(NULL, a, 4); }
static uint32_t at;
static void qw(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { sw_(at, a); sw_(at + 4, b); sw_(at + 8, c); sw_(at + 12, d); at += 16; }
static void label(uint32_t id) { qw(0x8001, 0x10000000, 0xE, 0); qw(id, 0xFF, 0x62, 0); }
#define LAB() ((uint32_t)(gfx_gs->siglblid >> 32))

int main(void)
{
    hle_mmio_init();
    gfx_glue_init();
    /* VIF1 chain: DIRECT LABEL 1 | FLUSHA, MARK 5, NOP + interrupt | (the same tag) ITOP, DIRECT LABEL 3 | END: ITOP 9 */
    at = 0x100000;
    qw(0x10000000 | 8, 0, 0, 0);
    qw(0, 0, 0, 0x50000002); label(1);
    qw(0x13000000, 0x07000005, 0x80000000, 0x04000008);
    qw(0, 0, 0, 0x50000002); label(3); qw(0, 0, 0, 0);
    qw(0x70000000 | 1, 0, 0, 0); qw(0x04000009, 0, 0, 0);
    /* the GIF list of the handler */
    at = 0x200000;
    qw(0x70000000 | 2, 0, 0, 0); label(2);
    w32(0x10009030, 0x100000); w32(0x10009020, 0); w32(0x1000E020, 2); w32(0x10009000, 0x105);
    EQ(LAB(), 1); EQ(intc[5], 1); EQ(dmac[1], 0); EQ(r32(0x10009000) & 0x100, 0x100); EQ(rt_cpcond0_hook(NULL), 0);
    EQ(r32(0x10003C30), 5); EQ(r32(0x10003C00) & 0xC00, 0xC00);
    /* what 0064f470 does: start the list, forget the mark, resume */
    w32(0x1000A030, 0x200000); w32(0x1000A000, 0x105); EQ(LAB(), 2); EQ(dmac[2], 1);
    w32(0x10003C30, 0xFFFF); w32(0x10003C10, 8);
    EQ(LAB(), 3); EQ(dmac[1], 1); EQ(r32(0x10009000) & 0x100, 0); EQ(gfx_vif[1].itops, 9);
    EQ(rt_cpcond0_hook(NULL), 1); EQ(r32(0x10003C00) & 0x1F000F00, 0);
    /* a stall in the last tag: nothing after END is read */
    at = 0x100000;
    qw(0x70000000 | 1, 0, 0, 0); qw(0x80000000, 0x04000001, 0, 0); qw(0x70000000 | 1, 0, 0, 0); qw(0x04000002, 0, 0, 0);
    w32(0x10009030, 0x100000); w32(0x10009000, 0x105); EQ(dmac[1], 1);
    w32(0x10003C10, 8); EQ(dmac[1], 2); EQ(gfx_vif[1].itops, 1);
    /* normal mode, stalled */
    at = 0x100000;
    qw(0x80000000, 0x04000003, 0, 0);
    w32(0x10009010, 0x100000); w32(0x10009020, 1); w32(0x10009000, 0x101); EQ(dmac[1], 2); EQ(gfx_vif[1].itops, 1);
    w32(0x10003C10, 8); EQ(dmac[1], 3); EQ(gfx_vif[1].itops, 3);
    /* the VIF1 FIFO; FINISH and SIGNAL reach CSR, SIGLBLID and INTC as IMR says (FINISH masked, SIGNAL not) */
    R5900Reg128 f = {.w = {0x04000007, 0, 0, 0}};
    hle_mem_write128(NULL, 0x10005000, &f); EQ(gfx_vif[1].itops, 7);
    R5900Reg128 g[3] = {{.w = {0x8002, 0x10000000, 0xE, 0}}, {.w = {0, 0, 0x61, 0}}, {.w = {0x33, 0xFF, 0x60, 0}}};
    w32(0x12001010, 0x7E00); EQ(r32(0x12001000) & 3, 0);
    for (int i = 0; i < 3; i++) hle_mem_write128(NULL, 0x10006000, &g[i]);
    EQ(r32(0x12001000) & 3, 3); EQ(intc[0], 1); EQ(r32(0x12001080), 0x33); w32(0x12001000, 2); EQ(r32(0x12001000) & 3, 1);
    /* PATH3 masked through VIF1: the GIF list waits, GIF_STAT shows it */
    f.w[0] = 0x06008000; hle_mem_write128(NULL, 0x10005000, &f);
    w32(0x1000A030, 0x200000); w32(0x1000A000, 0x105); EQ(LAB(), 3); EQ(r32(0x10003020), 0x42 | 2 << 24);
    f.w[0] = 0x06000000; hle_mem_write128(NULL, 0x10005000, &f); EQ(LAB(), 2); EQ(r32(0x10003020), 0);
    /* GS -> memory through VIF1 */
    scar_gs_put(gfx_gs, GS_CT32, 0, 1, 0, 0, 0xCAFE0001); scar_gs_put(gfx_gs, GS_CT32, 0, 1, 3, 1, 0xCAFE0002);
    scar_gs_write(gfx_gs, GSR_BITBLTBUF, 1 << 16); scar_gs_write(gfx_gs, GSR_TRXPOS, 0);
    scar_gs_write(gfx_gs, GSR_TRXREG, 4 | 2ull << 32); scar_gs_write(gfx_gs, GSR_TRXDIR, 1);
    w32(0x10009010, 0x300000); w32(0x10009020, 2); w32(0x10009000, 0x100);
    EQ(gw(0x300000), 0xCAFE0001); EQ(gw(0x30001C), 0xCAFE0002);
    gfx_glue_report();
    printf("core DMA + glue: %d failed\n", fails);
    return fails != 0;
}
