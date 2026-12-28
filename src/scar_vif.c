/* scar_vif.c - see scar_vif.h.
 *
 * The VU runs to its end inside mscal(), so FLUSHE / FLUSH / FLUSHA have nothing to wait for.
 * Interrupt bit: the code is carried out whole (with its data), then the VIF raises its interrupt and stops before the next
 * code. A MARK with the bit raises it without stopping (PCSX2's behaviour; this game marks and then sends a NOP with the
 * bit: its handler at 0064f470 reads VIF1_MARK, starts the GIF list of that number on DMA channel 2, sets MARK to 0xffff
 * and writes FBRST.STC). */
#include <stdlib.h>
#include <string.h>
#include "scar_gs.h"                                   /* scar_gfx_logf, SCAR_LOUD */
#include "scar_vif.h"

void scar_vif_init(ScarVif *v, int unit, uint8_t *micro, uint32_t micro_size, uint8_t *mem, uint32_t mem_size)
{
    memset(v, 0, sizeof *v);
    v->unit = unit;
    v->micro = micro; v->micro_size = micro_size;
    v->mem = mem; v->mem_size = mem_size;
}

void scar_vif_free(ScarVif *v)
{
    free(v->pend);
    v->pend = NULL;
    v->pend_n = v->pend_off = v->pend_cap = 0;
    v->pend_ref = NULL;
}

/* ---------------------------------------------------------------- UNPACK */
static uint32_t unpack_vectors(const ScarVif *v, uint32_t num)      /* vectors read from the stream */
{
    if (v->wl <= v->cl || !v->wl) return num;
    uint32_t rest = num % v->wl;
    return v->cl * (num / v->wl) + (rest < v->cl ? rest : v->cl);
}

static uint32_t unpack_words(const ScarVif *v, uint32_t cmd, uint32_t num)
{
    uint32_t vn = cmd >> 2 & 3, vl = cmd & 3, bits = vl == 3 ? 16 : (32u >> vl) * (vn + 1);
    return (unpack_vectors(v, num) * bits + 31) / 32;
}

static uint32_t element(const uint8_t *p, uint32_t vl, int usn)
{
    switch (vl) {
    case 0: { uint32_t w; memcpy(&w, p, 4); return w; }
    case 1: { uint16_t h; memcpy(&h, p, 2); return usn ? h : (uint32_t)(int32_t)(int16_t)h; }
    }
    return usn ? *p : (uint32_t)(int32_t)(int8_t)*p;
}

static void unpack(ScarVif *v)
{
    uint32_t code = v->code, cmd = code >> 24 & 0x7F, vn = cmd >> 2 & 3, vl = cmd & 3, num = code >> 16 & 0xFF;
    uint32_t addr = code & 0x3FF, usn = code >> 14 & 1, masked = cmd >> 4 & 1;
    if (!num) num = 256;
    if (v->unit && (code & 0x8000)) addr += v->tops;
    /* CL = WL = 0 is the state before any STCYCL: written contiguously, not as a filling write */
    uint32_t cl = v->cl, wl = v->wl;
    if (!wl) {
        if (cl) SCAR_LOUD(v->bad_wl, "VIF%d: UNPACK with CYCLE CL=%u WL=0 - written contiguously\n", v->unit, cl);
        cl = wl = 1;
    }
    int fill = wl > cl;
    uint32_t vectors = unpack_vectors(v, num), taken = 0, qmask = v->mem_size / 16 - 1, esz = 4u >> vl, vsz = esz * (vn + 1);
    const uint8_t *src = (const uint8_t *)v->buf, *end = src + (vl == 3 ? 2 : vsz) * vectors;
    uint32_t data[4] = {0, 0, 0, 0};
    v->unpack_qw += num;
    for (uint32_t i = 0, cyc = 0; i < num; i++) {
        int has = !fill || cyc < cl;
        if (has && taken < vectors) {
            if (vl == 3) {                             /* V4-5 */
                uint16_t h;
                memcpy(&h, src, 2);
                data[0] = (h & 31u) << 3; data[1] = (h >> 5 & 31u) << 3; data[2] = (h >> 10 & 31u) << 3; data[3] = h >> 15 << 7;
                src += 2;
            } else {
                switch (vn) {
                case 0: data[0] = data[1] = data[2] = data[3] = element(src, vl, usn); break;
                case 1: data[0] = data[2] = element(src, vl, usn); data[1] = data[3] = element(src + esz, vl, usn); break;
                case 2:                                /* W is not defined: the element that follows, as on the console */
                    for (int k = 0; k < 3; k++) data[k] = element(src + esz * k, vl, usn);
                    data[3] = src + vsz < end ? element(src + vsz, vl, usn) : 0;
                    break;
                default: for (int k = 0; k < 4; k++) data[k] = element(src + esz * k, vl, usn);
                }
                src += vsz;
            }
            taken++;
        } else if (!masked)
            SCAR_LOUD(v->fill_nodata, "VIF%d: filling UNPACK without a mask - the last data are repeated\n", v->unit);
        uint8_t *dst = v->mem + 16 * (size_t)(addr & qmask);
        uint32_t mrow = cyc < 3 ? cyc : 3;
        for (int k = 0; k < 4; k++) {
            uint32_t m = masked ? v->mask >> (8 * mrow + 2 * k) & 3 : 0, x;
            if (m == 3) continue;                      /* write protected */
            if (m == 1) x = v->row[k];
            else if (m == 2) x = v->col[mrow];
            else {
                x = data[k];
                if (vl != 3 || vn != 3) switch (v->mode) {
                case 1: x += v->row[k]; break;
                case 2: x = v->row[k] += x; break;
                case 3: v->row[k] = x; break;
                }
            }
            memcpy(dst + 4 * k, &x, 4);
        }
        addr++;
        if (++cyc == wl) {
            cyc = 0;
            if (!fill) addr += cl - wl;                /* skipping write */
        }
    }
}

/* ---------------------------------------------------------------- codes */
static void run(ScarVif *v, int addr)
{
    v->itop = v->itops;
    if (v->unit) {
        v->top = v->tops;
        if (v->stat & VIF_STAT_DBF) { v->tops = v->base; v->stat &= ~VIF_STAT_DBF; }
        else { v->tops = (v->base + v->ofst) & 0x3FF; v->stat |= VIF_STAT_DBF; }
    }
    if (v->mscal) v->mscal(v->user, v, addr);
    else SCAR_LOUD(v->lost, "VIF%d: program start with no VU connected\n", v->unit);
}

static int valid_code(const ScarVif *v, uint32_t cmd)
{
    if ((cmd & 0x60) == 0x60) return (cmd & 3) != 3 || (cmd & 15) == 15;      /* of the 5-bit forms only V4-5 exists */
    switch (cmd) {
    case 0x00: case 0x01: case 0x04: case 0x05: case 0x07: case 0x10: case 0x14: case 0x15: case 0x17: case 0x20:
    case 0x30: case 0x31: case 0x4A: return 1;
    case 0x02: case 0x03: case 0x06: case 0x11: case 0x13: case 0x50: case 0x51: return v->unit == 1;
    }
    return 0;
}

static uint32_t data_words(const ScarVif *v, uint32_t code)
{
    uint32_t cmd = code >> 24 & 0x7F, num = code >> 16 & 0xFF, imm = code & 0xFFFF;
    if ((cmd & 0x60) == 0x60) return unpack_words(v, cmd, num ? num : 256);
    switch (cmd) {
    case 0x20: return 1;
    case 0x30: case 0x31: return 4;
    case 0x4A: return (num ? num : 256) * 2;
    case 0x50: case 0x51: return (imm ? imm : 65536) * 4;
    }
    return 0;
}

static void finish(ScarVif *v)                         /* the code and all its data are here */
{
    uint32_t code = v->code, cmd = code >> 24 & 0x7F, imm = code & 0xFFFF;
    v->busy = 0;
    v->stat &= ~VIF_STAT_VPS;
    if ((cmd & 0x60) == 0x60) { if (!v->discard) unpack(v); }
    else switch (cmd) {
    case 0x01: v->cl = imm & 0xFF; v->wl = imm >> 8; break;
    case 0x02: v->ofst = imm & 0x3FF; v->stat &= ~VIF_STAT_DBF; v->tops = v->base; break;
    case 0x03: v->base = imm & 0x3FF; break;
    case 0x04: v->itops = imm & 0x3FF; break;
    case 0x05: v->mode = imm & 3; break;
    case 0x06: if (v->mask3) v->mask3(v->user, imm >> 15 & 1); break;
    case 0x07: v->mark = imm; v->stat |= VIF_STAT_MRK; break;
    case 0x14: case 0x15: run(v, imm); break;
    case 0x17: run(v, -1); break;
    case 0x20: v->mask = v->buf[0]; break;
    case 0x30: memcpy(v->row, v->buf, 16); break;
    case 0x31: memcpy(v->col, v->buf, 16); break;
    case 0x4A: {
        if (v->discard) break;
        uint32_t a = imm * 8, n = v->need * 4;
        const uint8_t *s = (const uint8_t *)v->buf;
        for (uint32_t i = 0; i < n; i += 8) memcpy(v->micro + ((a + i) & (v->micro_size - 1)), s + i, 8);
        if (v->micro_written) v->micro_written(v->user, a & (v->micro_size - 1), n);
        break;
    }
    }
    v->num = 0;
    if (v->irq_pending) {
        v->irq_pending = 0;
        v->stat |= VIF_STAT_INT;
        if (cmd != 0x07) {
            v->stat |= VIF_STAT_VIS;
            v->stalled = 1;
            v->stalls++;
        }
        if (v->irq) v->irq(v->user, v);
    }
}

static void begin(ScarVif *v, uint32_t code)
{
    uint32_t cmd = code >> 24 & 0x7F;
    v->code = code;
    v->codes[cmd]++;
    v->num = code >> 16 & 0xFF;
    if (code >> 31 && !(v->err & VIF_ERR_MII)) v->irq_pending = 1;
    if (!valid_code(v, cmd)) {
        SCAR_LOUD(v->bad_code, "VIF%d: undefined code %08x - %s\n", v->unit, code,
                  v->err & VIF_ERR_ME1 ? "ignored (ERR.ME1)" : "the VIF stops with ER1");
        if (!(v->err & VIF_ERR_ME1)) {
            v->stat |= VIF_STAT_ER1 | VIF_STAT_INT;
            v->irq_pending = 0;
            v->stalled = 1;
            v->stalls++;
            if (v->irq) v->irq(v->user, v);
            return;
        }
        v->code = 0;                                   /* as a NOP */
    }
    v->need = data_words(v, v->code);
    v->have = 0;
    v->busy = 1;
    v->stat |= 1;
    if (!v->need) finish(v);
}

uint32_t scar_vif_feed(ScarVif *v, const void *data, uint32_t nw)
{
    const uint8_t *p = data;
    uint32_t i = 0;
    while (i < nw && !v->stalled) {
        if (!v->busy) {
            uint32_t code;
            memcpy(&code, p + 4 * (size_t)i, 4);
            i++;
            begin(v, code);
            continue;
        }
        uint32_t n = nw - i, left = v->need - v->have, cmd = v->code >> 24 & 0x7F;
        if (n > left) n = left;
        if (cmd == 0x50 || cmd == 0x51) {              /* passed on as it comes, in whole quadwords */
            uint32_t k = v->have & 3;
            if (!k && n >= 4) {
                n &= ~3u;
                if (v->direct) v->direct(v->user, p + 4 * (size_t)i, n / 4);
            } else {
                if (n > 4 - k) n = 4 - k;
                memcpy(v->buf + k, p + 4 * (size_t)i, 4 * n);
                if (k + n == 4 && v->direct) v->direct(v->user, (const uint8_t *)v->buf, 1);
            }
            if (!v->direct) SCAR_LOUD(v->lost, "VIF%d: DIRECT data with no GIF connected\n", v->unit);
        } else if (!v->discard || (cmd < 0x60 && cmd != 0x4A)) memcpy(v->buf + v->have, p + 4 * (size_t)i, 4 * n);
        v->have += n;
        i += n;
        if (v->have == v->need) finish(v);
    }
    return i;
}

/* ---------------------------------------------------------------- DMA source, resume */
static void drain(ScarVif *v)
{
    while (v->pend_off < v->pend_n && !v->stalled) {
        size_t n = v->pend_n - v->pend_off;
        if (v->pend_ref) {
            v->pend_off += scar_vif_feed(v, v->pend_ref + 4 * v->pend_off, (uint32_t)n);
            continue;
        }
        /* (mscal or irq callbacks may add more at the end meanwhile and move the buffer: feed a bounded copy) */
        uint32_t tmp[256];
        if (n > 256) n = 256;
        memcpy(tmp, v->pend + v->pend_off, 4 * n);
        v->pend_off += scar_vif_feed(v, tmp, (uint32_t)n);
    }
    if (v->pend_off == v->pend_n) { v->pend_off = v->pend_n = 0; v->pend_ref = NULL; }
}

int scar_vif_dma(ScarVif *v, const void *data, uint32_t nw)
{
    uint32_t n = 0;
    if (!v->stalled && v->pend_n) drain(v);
    if (!v->stalled && !v->pend_n) n = scar_vif_feed(v, data, nw);
    if (n < nw) {
        size_t k = nw - n;
        if (v->discard && !v->pend_n && k > 64) {      /* as the console: a stalled DMA leaves them where they are */
            v->pend_ref = (const uint8_t *)data + 4 * (size_t)n;
            v->pend_n = k;
            v->held_words += k;
            return !v->stalled;
        }
        const uint8_t *ref = v->pend_ref;
        if (v->pend_n + k > v->pend_cap) {
            size_t cap = v->pend_cap ? v->pend_cap : 4096;
            while (cap < v->pend_n + k) cap *= 2;
            uint32_t *q = realloc(v->pend, 4 * cap);
            if (!q) {
                SCAR_LOUD(v->lost, "VIF%d: no memory for %u words held by a stall - LOST\n", v->unit, (unsigned)k);
                return 0;
            }
            v->pend = q;
            v->pend_cap = cap;
        }
        if (ref) { memcpy(v->pend, ref, 4 * v->pend_n); v->pend_ref = NULL; }
        memcpy(v->pend + v->pend_n, (const uint8_t *)data + 4 * (size_t)n, 4 * k);
        v->pend_n += k;
        v->held_words += k;
    }
    return !v->stalled;
}

/* ---------------------------------------------------------------- registers */
uint32_t scar_vif_reg_read(const ScarVif *v, uint32_t off)
{
    switch (off) {
    case 0x00: {
        size_t q = (v->pend_n - v->pend_off + 3) / 4, max = v->unit ? 16 : 8;
        return v->stat | (uint32_t)(q > max ? max : q) << 24;
    }
    case 0x20: return v->err;
    case 0x30: return v->mark;
    case 0x40: return v->cl | v->wl << 8;
    case 0x50: return v->mode;
    case 0x60: return v->num;
    case 0x70: return v->mask;
    case 0x80: return v->code;
    case 0x90: return v->itops;
    case 0xA0: return v->base;
    case 0xB0: return v->ofst;
    case 0xC0: return v->tops;
    case 0xD0: return v->itop;
    case 0xE0: return v->top;
    }
    if (off >= 0x100 && off < 0x140 && !(off & 15)) return v->row[off >> 4 & 3];
    if (off >= 0x140 && off < 0x180 && !(off & 15)) return v->col[off >> 4 & 3];
    return 0;
}

void scar_vif_reg_write(ScarVif *v, uint32_t off, uint32_t x)
{
    switch (off) {
    case 0x10:                                         /* FBRST */
        if (x & 1) {                                   /* RST: the code in progress and the FIFO are gone */
            if (v->busy || v->pend_n)
                SCAR_LOUD(v->busy_reset, "VIF%d: reset with work unfinished (code %08x, %u words waiting) - dropped\n",
                          v->unit, v->code, (unsigned)(v->pend_n - v->pend_off));
            v->busy = v->stalled = v->irq_pending = 0;
            v->pend_n = v->pend_off = 0;
    v->pend_ref = NULL;
            v->stat = v->err = v->mark = v->num = v->code = v->mode = v->cl = v->wl = 0;
            v->base = v->ofst = v->tops = v->top = v->itop = v->itops = v->mask = 0;
        }
        if (x & 2) { v->stat |= VIF_STAT_VFS; v->stalled = 1; }      /* FBK */
        if (x & 4) { v->stat |= VIF_STAT_VSS; v->stalled = 1; }      /* STP */
        if (x & 8) {                                   /* STC */
            v->stat &= ~(VIF_STAT_VSS | VIF_STAT_VFS | VIF_STAT_VIS | VIF_STAT_INT | 0x3000u);
            v->stalled = 0;
            drain(v);
        }
        return;
    case 0x20: v->err = x & 7; return;
    case 0x30: v->mark = x & 0xFFFF; v->stat &= ~VIF_STAT_MRK; return;
    }
    /* the others are read-only */
}

void scar_vif_report(const ScarVif *v)
{
    uint64_t un = 0;
#define U(x) (unsigned long long)(x)
    for (int i = 0x60; i < 0x80; i++) un += v->codes[i];
    scar_gfx_logf("VIF%d: UNPACK %llu (%llu qw), MPG %llu, MSCAL %llu, MSCALF %llu, MSCNT %llu, DIRECT %llu, DIRECTHL %llu, MARK "
                  "%llu, stalls %llu (%llu words held)\n", v->unit, U(un), U(v->unpack_qw), U(v->codes[0x4A]),
                  U(v->codes[0x14]), U(v->codes[0x15]), U(v->codes[0x17]), U(v->codes[0x50]), U(v->codes[0x51]),
                  U(v->codes[7]), U(v->stalls), U(v->held_words));
    if (v->bad_code | v->bad_wl | v->fill_nodata | v->lost | v->busy_reset)
        scar_gfx_logf("VIF%d PROBLEMS: undefined codes %llu, CYCLE with WL=0 %llu, unmasked filling writes %llu, lost data or "
                      "starts %llu, resets with work left %llu\n", v->unit, U(v->bad_code), U(v->bad_wl), U(v->fill_nodata),
                      U(v->lost), U(v->busy_reset));
#undef U
}
