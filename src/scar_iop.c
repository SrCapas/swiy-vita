/* scar_iop.c - Scarface's IOP side on the PS2RC runtime (runtime glue only; the game's modules are translated by
 * ps2rc.iop, see tools/Convert-Iop.ps1).
 *
 * What the core does not cover and this file does:
 *   - the game reads its IRX files from its archives into IOP memory and starts them from there
 *     (_sceSifLoadModuleBuffer): the image is identified by its bytes (MD5) and the translated module is started;
 *   - sceCdReadIOPm reads the disc into IOP memory; sceSifGetOtherData copies IOP memory to the EE;
 *   - the translated modules run at fixed addresses: these are reserved in the IOP heap before the game can allocate;
 *   - the free-memory queries answer from the runtime's block list. The game takes (largest free block - 52 KB) as its
 *     sound buffer, so modules the core emulates are charged their real image size too;
 *   - AUDIO.IRX busy-waits on GetSystemTime: the IOP clock moves while it is polled;
 *   - imports missing in the core's table: implemented, or refused loudly with an error code and a counter.
 *
 * EE-side functions (HLE_FN) run on the game thread. IOP-side ones (static, IopCpu *) may run on the core's IOP worker:
 * they log through iop_rt_log only. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "scar_iop.h"
#include "scar_disc.h"

#ifndef HLE_HAVE_IOP_RT
#error "scar_iop.c needs the translated modules: pack.toml [build] iop_modules"
#endif
/* (the core's scheduler and the IOP runtime use the same names for their thread states) */
#define TS_FREE IOP_TS_FREE
#define TS_DORMANT IOP_TS_DORMANT
#define TS_READY IOP_TS_READY
#define TS_RUN IOP_TS_RUN
#define TS_WAIT IOP_TS_WAIT
#include "iop_rt_int.h"
#include "hle_spu2.h"

/* IOP kernel error codes (documented values) */
enum { E_ERROR = -1, E_ILLEGAL_OBJECT = -201, E_UNKNOWN_MODULE = -202, E_NOFILE = -203, E_FILEERR = -204,
       E_CAN_NOT_STOP = -209, E_NOT_REMOVABLE = -211 };

/* ------------------------------------------------------------------ unsupported calls: loud once, counted always */
enum {
    U_STARTMODULE, U_LOADBUFFER_IOP, U_RELEASELIB, U_SIFBIND, U_SIFCALL, U_SIFREMOVE, U_TERMINATE, U_REFERTHREAD,
    U_PITCH2NOTE, U_PROCBATCH, U_STOPTRANS, U_EFFECTMODE, U_MODULE, U_STOP_TRANSLATED, U_LOADIOPHEAP, U_CDPATTERN,
    U_BADRANGE, U_NOMEM, U_BADFREE, U_COUNT
};
static const char *const u_name[U_COUNT] = {
    "IOP modload StartModule", "IOP modload LoadModuleBuffer", "IOP loadcore ReleaseLibraryEntries",
    "IOP sceSifBindRpc (IOP -> EE RPC)", "IOP sceSifCallRpc (IOP -> EE RPC)", "IOP sceSifRemoveRpc / RemoveRpcQueue",
    "IOP TerminateThread", "IOP ReferThreadStatus", "libsd Pitch2Note", "libsd ProcBatch / ProcBatchEx",
    "libsd StopTrans / CleanEffectWorkArea", "libsd SetEffectMode / SetEffectModeParams",
    "load of a module nobody can run", "stop / unload of a translated module", "sceSifLoadIopHeap",
    "sceCdReadIOPm with raw sectors", "transfer outside IOP memory or over a translated module",
    "IOP heap exhausted", "free of an IOP address that is no block",
};
static uint32_t u_count[U_COUNT];

static int unsup(int k) { return u_count[k]++ == 0; }
#define UNSUP(k, ...) do { if (unsup(k)) { LOG("SCAR IOP: UNSUPPORTED %s: ", u_name[k]); LOG(__VA_ARGS__); LOG("\n"); } } while (0)

uint32_t scar_iop_unsupported_total(void)
{
    uint32_t n = 0;
    for (int k = 0; k < U_COUNT; k++) n += u_count[k];
    return n;
}

static void unsup_iop(IopCpu *c, int k)
{
    if (unsup(k))
        iop_rt_log(c->rt, 0, "SCAR IOP: UNSUPPORTED %s (a0 %08x a1 %08x a2 %08x, caller %08x): answered with an error\n",
                   u_name[k], iop_arg(c, 0), iop_arg(c, 1), iop_arg(c, 2), c->r[31]);
    iop_ret(c, (uint32_t)E_ERROR);
}
#define REFUSE(fn, k) static void fn(IopCpu *c) { unsup_iop(c, k); }
REFUSE(b_start_module, U_STARTMODULE)
REFUSE(b_load_buffer, U_LOADBUFFER_IOP)
REFUSE(b_release_lib, U_RELEASELIB)
REFUSE(b_sif_bind, U_SIFBIND)
REFUSE(b_sif_call, U_SIFCALL)
REFUSE(b_sif_remove, U_SIFREMOVE)
REFUSE(b_terminate, U_TERMINATE)
REFUSE(b_refer_thread, U_REFERTHREAD)
REFUSE(b_pitch2note, U_PITCH2NOTE)
REFUSE(b_procbatch, U_PROCBATCH)
REFUSE(b_stop_trans, U_STOPTRANS)
REFUSE(b_effect_mode, U_EFFECTMODE)

/* ------------------------------------------------------------------ MD5 (RFC 1321) */
static void md5_hex(const uint8_t *p, uint32_t n, char out[33])
{
    static const uint8_t s[16] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};
    static const uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    uint64_t total = ((uint64_t)n + 9 + 63) & ~63ull, bits = (uint64_t)n * 8;
    for (uint64_t o = 0; o < total; o += 64) {
        uint32_t w[16] = {0};
        for (int i = 0; i < 64; i++) {
            uint64_t q = o + (uint64_t)i;
            uint32_t b = q < n ? p[q] : q == n ? 0x80u : q >= total - 8 ? (uint32_t)(bits >> (8 * (q - (total - 8)))) & 0xFF : 0;
            w[i >> 2] |= b << (8 * (i & 3));
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        for (int i = 0; i < 64; i++) {
            uint32_t f, g;
            if (i < 16) f = (b & c) | (~b & d), g = (uint32_t)i;
            else if (i < 32) f = (d & b) | (~d & c), g = (5u * (uint32_t)i + 1) & 15;
            else if (i < 48) f = b ^ c ^ d, g = (3u * (uint32_t)i + 5) & 15;
            else f = c ^ (b | ~d), g = (7u * (uint32_t)i) & 15;
            uint32_t t = a + f + K[i] + w[g], r = s[(i >> 4) * 4 + (i & 3)];
            a = d, d = c, c = b, b += t << r | t >> (32 - r);
        }
        h[0] += a, h[1] += b, h[2] += c, h[3] += d;
    }
    for (int i = 0; i < 16; i++) snprintf(out + 2 * i, 3, "%02x", (unsigned)(h[i >> 2] >> (8 * (i & 3)) & 0xFF));
}

/* ------------------------------------------------------------------ what an IRX image is */
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }

/* the Sony library modules on the disc: their EE side is hooked (libcdvd, libpad, libmc) or their exports are the IOP
   runtime's (libsd), so nothing of them has to run */
static const char *const hle_mods[][2] = {   /* .iopmod name, file name */
    {"Sound_Device_Library", "LIBSD"}, {"sio2man", "SIO2MAN"}, {"padman", "PADMAN"}, {"mcman", "MCMAN"}, {"mcserv", "MCSERV"},
};

int scar_iop_identify(const uint8_t *b, uint32_t avail, ScarIrx *x)
{
    memset(x, 0, sizeof *x);
    if (avail < 52 || memcmp(b, "\x7f" "ELF\1\1", 6) != 0 || le16(b + 18) != 8) return SCAR_IRX_BAD;
    uint32_t phoff = le32(b + 28), shoff = le32(b + 32), phsz = le16(b + 42), phn = le16(b + 44), shsz = le16(b + 46), shn = le16(b + 48);
    if (phsz < 32 || shsz < 40 || !shn || phoff > avail || (uint64_t)phoff + phn * phsz > avail ||
        shoff > avail || (uint64_t)shoff + shn * shsz > avail) return SCAR_IRX_BAD;
    uint32_t end = shoff + shn * shsz, meta = 0, metasz = 0;
    if (phoff + phn * phsz > end) end = phoff + phn * phsz;
    for (uint32_t i = 0; i < phn; i++) {
        const uint8_t *p = b + phoff + i * phsz;
        uint32_t off = le32(p + 4), fsz = le32(p + 16);
        if ((uint64_t)off + fsz > avail) return SCAR_IRX_BAD;
        if (off + fsz > end) end = off + fsz;
        if (le32(p) == 1 && le32(p + 20) > x->mem_size) x->mem_size = le32(p + 20);
    }
    for (uint32_t i = 0; i < shn; i++) {
        const uint8_t *s = b + shoff + i * shsz;
        uint32_t type = le32(s + 4), off = le32(s + 16), sz = le32(s + 20);
        if (type == 0 || type == 8) continue;                 /* unused, .bss */
        if ((uint64_t)off + sz > avail) return SCAR_IRX_BAD;
        if (off + sz > end) end = off + sz;
        if (type == 0x70000080u) meta = off, metasz = sz;     /* .iopmod */
    }
    if (metasz < 27) return SCAR_IRX_BAD;
    x->file_size = end;
    x->entry = le32(b + meta + 4), x->gp = le32(b + meta + 8), x->text = le32(b + meta + 12), x->data = le32(b + meta + 16);
    x->bss = le32(b + meta + 20), x->version = le16(b + meta + 24);
    for (uint32_t k = 0; k + 1 < sizeof x->name && 26 + k < metasz && b[meta + 26 + k]; k++) x->name[k] = (char)b[meta + 26 + k];
    md5_hex(b, end, x->md5);
    for (const HleIopModuleEntry *e = hle_iop_modules; e->file; e++)
        if (strcmp(e->mod->md5, x->md5) == 0) { x->mod = e; return SCAR_IRX_TRANSLATED; }
    for (const HleIopModuleEntry *e = hle_iop_modules; e->file; e++)
        if (strcmp(e->mod->name, x->name) == 0) { x->mod = e; return SCAR_IRX_MISMATCH; }
    for (size_t k = 0; k < sizeof hle_mods / sizeof hle_mods[0]; k++)
        if (strcmp(hle_mods[k][0], x->name) == 0) return SCAR_IRX_HLE;
    return SCAR_IRX_UNKNOWN;
}

/* ------------------------------------------------------------------ IOP memory accounting */
void scar_iop_mem(IopRt *rt, ScarIopMem *m)
{
    memset(m, 0, sizeof *m);
    m->total = rt->mem_size;
    m->blocks = rt->nblocks;
    uint32_t at = rt->heap_lo;
    for (int i = 0; i <= rt->nblocks; i++) {
        uint32_t to = i < rt->nblocks ? rt->blocks[i].addr : rt->heap_hi, gap = to > at ? to - at : 0;
        m->free += gap;
        if (gap > m->max_free) m->max_free = gap;
        if (i < rt->nblocks) at = rt->blocks[i].addr + rt->blocks[i].size;
    }
}

int scar_iop_block(IopRt *rt, uint32_t addr, uint32_t *top, uint32_t *size)
{
    uint32_t at = rt->heap_lo;
    addr &= 0x1FFFFFFFu;
    for (int i = 0; i <= rt->nblocks; i++) {
        uint32_t to = i < rt->nblocks ? rt->blocks[i].addr : rt->heap_hi;
        if (addr >= at && addr < to) { *top = at | 0x80000000u, *size = (to - at) | 0x80000000u; return 0; }
        if (i == rt->nblocks) break;
        at = to + rt->blocks[i].size;
        if (addr >= to && addr < at) { *top = to, *size = rt->blocks[i].size; return 0; }
    }
    return -1;
}

/* the translated modules' addresses, taken before the game's first allocation and given to the loader at the load */
#define MAX_TRANSLATED IOP_MAX_MODULES
static uint8_t reserved[MAX_TRANSLATED], resident[MAX_TRANSLATED];

static IopRt *iop(void)
{
    IopRt *rt = hle_iop_rt_handle();
    if (!rt) { LOG("SCAR IOP: FATAL no IOP runtime\n"); hle_exit(3); }
    return rt;
}

/* [addr, addr + n) lies in IOP memory and does not touch a translated module: its offset, else -1 (reported) */
static int64_t iop_range(IopRt *rt, uint32_t addr, uint32_t n, const char *what)
{
    uint32_t a = addr & IOP_MEM_MASK;
    int bad = n > rt->mem_size || a > rt->mem_size - n;
    for (int i = 0; !bad && hle_iop_modules[i].file; i++) {
        const IopModule *m = hle_iop_modules[i].mod;
        bad = (reserved[i] || resident[i]) && a < m->base + m->image_size && a + n > m->base;
    }
    if (!bad) return a;
    UNSUP(U_BADRANGE, "%s: IOP %08x, %u bytes: refused", what, addr, n);
    return -1;
}

/* ------------------------------------------------------------------ the modules the game loaded */
#define MAX_MODS 32
typedef struct { int id, kind; uint32_t mem, base; ScarIrx x; } Mod;    /* mem: the IOP block charged for an HLE module */
static Mod mods[MAX_MODS];
static int nmods, next_id = 1;

static int add_mod(IopRt *rt, int kind, const ScarIrx *x)
{
    if (nmods == MAX_MODS) { LOG("SCAR IOP: FATAL more than %d modules\n", MAX_MODS); hle_exit(3); }
    Mod *m = &mods[nmods++];
    memset(m, 0, sizeof *m);
    m->id = next_id++;
    m->kind = kind;
    m->x = *x;
    if (kind == SCAR_IRX_TRANSLATED) m->base = x->mod->mod->base;
    else if (x->mem_size) {
        m->base = m->mem = iop_rt_alloc(rt, x->mem_size, 0, 0);
        if (!m->mem) UNSUP(U_NOMEM, "module %s, %u bytes", x->name, x->mem_size);
    }
    return m->id;
}

/* start the module of an IRX image: its id, or a negative error; *res = its start routine's result */
static int start_module(const uint8_t *image, uint32_t avail, uint32_t arglen, const char *args, const char *from, int *res)
{
    IopRt *rt = iop();
    ScarIrx x;
    int kind = scar_iop_identify(image, avail, &x);
    *res = 0;
    if (kind == SCAR_IRX_HLE) {
        int id = add_mod(rt, kind, &x);
        LOG("SCAR IOP: module %d \"%s\" from %s: services provided by the core\n", id, x.name, from);
        return id;
    }
    if (kind != SCAR_IRX_TRANSLATED) {
        u_count[U_MODULE]++;                                  /* (every one is named: they are few) */
        LOG("SCAR IOP: UNSUPPORTED %s: \"%s\" (md5 %s) from %s: %s\n", u_name[U_MODULE], x.name, x.md5, from,
            kind == SCAR_IRX_BAD ? "not an IRX image" : kind == SCAR_IRX_MISMATCH ? "another build than the translated one" : "not translated");
        return E_ILLEGAL_OBJECT;
    }
    int k = (int)(x.mod - hle_iop_modules);
    if (resident[k]) {                                        /* as the module itself answers on the console */
        *res = 1;
        LOG("SCAR IOP: \"%s\" from %s is already resident: not started again\n", x.name, from);
        return next_id++;
    }
    if (reserved[k]) {
        iop_rt_free(rt, x.mod->mod->base);                    /* iop_rt_load takes exactly this block again */
        reserved[k] = 0;
    }
    if (!hle_iop_rt_load(x.mod->file, arglen, args, res)) { LOG("SCAR IOP: %s: the core does not know it\n", x.mod->file); return E_ERROR; }
    LOG("SCAR IOP: \"%s\" from %s is %s: started at %05x, result %d\n", x.name, from, x.mod->file, x.mod->mod->base, *res);
    if (*res < 0) return E_ERROR;
    if ((*res & 3) == 1) return next_id++;                    /* NO_RESIDENT_END: not kept */
    resident[k] = 1;                                          /* 0 RESIDENT_END, 2 REMOVABLE_RESIDENT_END (SDRDRV) */
    return add_mod(rt, kind, &x);
}

static const char *arg_block(R5900Ctx *c, int k) { return ARG(k) ? (const char *)gptr(ARG(k + 1), ARG(k)) : NULL; }

/* _sceSifLoadModuleBuffer(IOP address, arglen, args, int *modres) */
HLE_FN(scar_sifLoadModuleBuffer)
{
    IopRt *rt = iop();
    uint32_t a = ARG(0) & IOP_MEM_MASK;
    char from[32];
    int res;
    snprintf(from, sizeof from, "IOP memory %05x", a);
    int id = a < rt->mem_size ? start_module(rt->mem + a, rt->mem_size - a, ARG(1), arg_block(c, 1), from, &res) : E_ILLEGAL_OBJECT;
    if (id >= 0 && ARG(3)) sw_(ARG(3), (uint32_t)res);
    RET(id);
}

/* _sceSifLoadModule(path, arglen, args, int *modres, fno) */
HLE_FN(scar_sifLoadModule)
{
    const char *path = gstr(ARG(0));
    uint32_t lsn, size;
    int res = 0, id = E_NOFILE;
    if (strncmp(path, "rom0:", 5) == 0) {                     /* the console's own copy of a library module */
        ScarIrx x;
        memset(&x, 0, sizeof x);
        for (size_t k = 0; k < sizeof hle_mods / sizeof hle_mods[0]; k++) {
            const char *f = path + 5;
            if (*f == 'X') f++;                               /* XSIO2MAN ... */
            if (strcmp(f, hle_mods[k][1]) == 0) { snprintf(x.name, sizeof x.name, "%s", hle_mods[k][0]); id = add_mod(iop(), SCAR_IRX_HLE, &x); }
        }
    } else if (hle_disc_lookup(path, &lsn, &size) && size && size < (4u << 20)) {
        uint32_t ns = (size + 2047) / 2048;
        uint8_t *b = malloc((size_t)ns * 2048);
        id = b && hle_disc_read_lsn(lsn, ns, b) == 0 ? start_module(b, size, ARG(1), arg_block(c, 1), path, &res) : E_FILEERR;
        free(b);
    }
    if (id < 0) LOG("SCAR IOP: module load \"%s\" failed: %d\n", path, id);
    else if (ARG(3)) sw_(ARG(3), (uint32_t)res);
    RET(id);
}

static Mod *mod_by_id(int id)
{
    for (int i = 0; i < nmods; i++) if (mods[i].id == id) return &mods[i];
    return NULL;
}

HLE_FN(scar_sifSearchModuleByName)
{
    const char *name = gstr(ARG(0));
    int id = E_UNKNOWN_MODULE;
    for (int i = 0; i < nmods; i++) if (strcmp(mods[i].x.name, name) == 0) id = mods[i].id;
    RET(id);
}

/* sceSifStopModule(id, arglen, args, int *result): the core's own modules have nothing to stop (NO_RESIDENT_END); the
   runtime cannot take a translated module out again */
HLE_FN(scar_sifStopModule)
{
    Mod *m = mod_by_id(SARG(0));
    if (!m) { RET(E_UNKNOWN_MODULE); return; }
    if (m->kind == SCAR_IRX_TRANSLATED) {
        UNSUP(U_STOP_TRANSLATED, "\"%s\" keeps running", m->x.name);
        RET(E_CAN_NOT_STOP);
        return;
    }
    if (ARG(3)) sw_(ARG(3), 1);
    RET(m->id);
}

HLE_FN(scar_sifUnloadModule)
{
    IopRt *rt = iop();
    Mod *m = mod_by_id(SARG(0));
    if (!m) { RET(E_UNKNOWN_MODULE); return; }
    if (m->kind == SCAR_IRX_TRANSLATED) {
        UNSUP(U_STOP_TRANSLATED, "\"%s\" stays loaded", m->x.name);
        RET(E_NOT_REMOVABLE);
        return;
    }
    int id = m->id;
    if (m->mem) iop_rt_free(rt, m->mem);
    *m = mods[--nmods];
    RET(id);
}

/* ------------------------------------------------------------------ the IOP heap from the EE */
static uint32_t n_alloc, n_free, n_query;

HLE_FN(scar_sifAllocIopHeap)
{
    uint32_t n = ARG(0), a = iop_rt_alloc(iop(), n, 0, 0);
    n_alloc++;
    if (!a) {
        ScarIopMem m;
        scar_iop_mem(iop(), &m);
        UNSUP(U_NOMEM, "%u bytes asked, %u free, largest block %u: answered 0", n, m.free, m.max_free);
    }
    VLOG("SCAR IOP: alloc %u -> %05x\n", n, a);
    RET(a);
}

HLE_FN(scar_sifFreeIopHeap)
{
    uint32_t a = ARG(0) & 0x1FFFFFFFu;
    int r = E_ERROR;
    IopRt *rt = iop();
    for (int i = 0; hle_iop_modules[i].file; i++)             /* never a module's own memory */
        if ((reserved[i] || resident[i]) && a == hle_iop_modules[i].mod->base) a = 0;
    if (a) r = iop_rt_free(rt, a);
    n_free++;
    if (r < 0) UNSUP(U_BADFREE, "%08x: answered %d", ARG(0), r);
    VLOG("SCAR IOP: free %08x -> %d\n", ARG(0), r);
    RET(r);
}

HLE_FN(scar_sifQueryMemSize) { n_query++; RET(iop()->mem_size); }

HLE_FN(scar_sifQueryMaxFreeMemSize)
{
    ScarIopMem m;
    scar_iop_mem(iop(), &m);
    n_query++;
    LOG("SCAR IOP: largest free block %u bytes (free %u of %u, %d blocks)\n", m.max_free, m.free, m.total, m.blocks);
    RET(m.max_free);
}

HLE_FN(scar_sifQueryTotalFreeMemSize)
{
    ScarIopMem m;
    scar_iop_mem(iop(), &m);
    n_query++;
    RET(m.free);
}

HLE_FN(scar_sifQueryBlockTopAddress)
{
    uint32_t top, size;
    n_query++;
    RET(scar_iop_block(iop(), ARG(0), &top, &size) == 0 ? top : (uint32_t)E_ERROR);
}

HLE_FN(scar_sifQueryBlockSize)
{
    uint32_t top, size;
    n_query++;
    RET(scar_iop_block(iop(), ARG(0), &top, &size) == 0 ? size : (uint32_t)E_ERROR);
}

HLE_FN(scar_sifLoadIopHeap)
{
    UNSUP(U_LOADIOPHEAP, "\"%s\" -> IOP %08x: answered with an error", gstr(ARG(0)), ARG(1));
    RET(E_ERROR);
}

/* ------------------------------------------------------------------ disc and SIF transfers */
static uint64_t cd_iop_reads, cd_iop_sectors, other_reads, other_bytes;

HLE_SCE(sceCdCallback);                                   /* the core's (hle_sce.c) */

/* sceCdReadIOPm(lsn, sectors, IOP buffer, sceCdRMode *): as the core's sceCdRead (done at once, then the callback with
   SCECdFuncRead), into IOP memory. 1 = started, 0 = refused. The music comes this way, and with --cd-async another core reads it: the function
   that asks (0x75af20) waits for this and for sceCdRead alike, in sceCdSync */
HLE_FN(scar_cdReadIOPm)
{
    uint32_t lsn = ARG(0), n = ARG(1), buf = ARG(2), mode = ARG(3);
    IopRt *rt = iop();
    if (mode && gb(mode + 2) != 0) {
        UNSUP(U_CDPATTERN, "lsn %u, data pattern %u", lsn, gb(mode + 2));
        RET(0);
        return;
    }
    int64_t a = n && n <= rt->mem_size / 2048 ? iop_range(rt, buf, n * 2048, "sceCdReadIOPm") : -1;
    if (a >= 0 && scar_disc_start(c, lsn, n, rt->mem + a)) {
        cd_iop_reads++;
        cd_iop_sectors += n;
        RET(1);
        return;
    }
    const double t = hle_host_seconds();
    if (a < 0 || hle_disc_read_lsn(lsn, n, rt->mem + a) != 0) {
        LOG("SCAR IOP: sceCdReadIOPm(lsn %u, %u sectors, IOP %08x) refused\n", lsn, n, buf);
        RET(0);
        return;
    }
    scar_disc_stopped(n, t);
    cd_iop_reads++;
    cd_iop_sectors += n;
    VLOG("SCAR IOP: sceCdReadIOPm(lsn %u, %u sectors) -> %05x\n", lsn, n, (uint32_t)a);
    c->r[4].d[0] = 0;                                         /* the callback is the core's: take it out, put it back */
    HLE_CALL(sceCdCallback)(c);
    uint32_t cb = (uint32_t)c->r[2].d[0];
    c->r[4].d[0] = cb;
    HLE_CALL(sceCdCallback)(c);
    if (cb) hle_call_intr(cb, 1, (uint32_t)c->r[28].d[0]);
    RET(1);
}

/* sceSifGetOtherData(rd, IOP src, EE dst, size, mode): done at once (sceSifCheckStatRpc says so); 0 = ok */
HLE_FN(scar_sifGetOtherData)
{
    uint32_t src = ARG(1), dst = ARG(2), n = ARG(3), a = src & IOP_MEM_MASK;
    IopRt *rt = iop();
    if (n > rt->mem_size || a > rt->mem_size - n) {
        UNSUP(U_BADRANGE, "sceSifGetOtherData: IOP %08x, %u bytes: refused", src, n);
        RET(E_ERROR);
        return;
    }
    if (n) {
        void *p = gptr(dst, n);
        hle_ram_writing(p, n);
        memcpy(p, rt->mem + a, n);
        hle_ram_wrote(p, n);
    }
    other_reads++;
    other_bytes += n;
    RET(0);
}

/* ------------------------------------------------------------------ IOP imports */

/* GetSystemTime: the virtual clock stands still while a thread runs, so a loop that waits for it would never end. The
   first reads at one time are free (a thread that takes the time around its work); from then on a read costs what the
   loop around it takes on the console */
#define POLL_FREE 4
#define POLL_US 4
static uint64_t poll_at = ~0ull, poll_us;
static unsigned poll_n;
static void b_get_system_time(IopCpu *c)
{
    static IopFn real;
    IopRt *rt = c->rt;
    if (rt->now_us != poll_at) poll_at = rt->now_us, poll_n = 0;
    if (++poll_n > POLL_FREE) {
        iop_rt_advance_us(rt, POLL_US);
        poll_us += POLL_US;
        poll_at = rt->now_us;                                 /* (poll_n stays: the loop goes on) */
    }
    if (!real) real = iop_rt_builtin("thbase", 34, 0);
    real(c);
    iop_rt_preempt_check(rt);                                 /* a delay may have ended */
}

/* modload GetModuleIdList(int *list, int max, int *count): the number written */
static void b_module_ids(IopCpu *c)
{
    uint32_t list = iop_arg(c, 0), max = iop_arg(c, 1), cnt = iop_arg(c, 2), n = 0;
    for (; n < (uint32_t)nmods && n < max; n++) wr32(c->rt, list + 4 * n, (uint32_t)mods[n].id);
    if (cnt) wr32(c->rt, cnt, (uint32_t)nmods);
    iop_ret(c, n);
}

/* modload ReferModuleStatus(id, ModuleStatus *) */
static void b_module_status(IopCpu *c)
{
    IopRt *rt = c->rt;
    Mod *m = mod_by_id((int)iop_arg(c, 0));
    uint32_t p = iop_arg(c, 1);
    if (!m) { iop_ret(c, (uint32_t)E_UNKNOWN_MODULE); return; }
    memset(MEMP(rt, p), 0, 88);
    memcpy(MEMP(rt, p), m->x.name, strlen(m->x.name));
    wr32(rt, p + 56, (m->x.version & 0xFFFF) | 3u << 16);     /* flags 3: started, resident */
    wr32(rt, p + 60, (uint32_t)m->id);
    wr32(rt, p + 64, m->base + m->x.entry);
    wr32(rt, p + 68, m->base + m->x.gp);
    wr32(rt, p + 72, m->base);
    wr32(rt, p + 76, m->x.text);
    wr32(rt, p + 80, m->x.data);
    wr32(rt, p + 84, m->x.bss);
    iop_ret(c, 0);
}

/* sysclib 8, look_ctype_table(ch): the C library's class bits */
static void b_ctype(IopCpu *c)
{
    int ch = (int)(iop_arg(c, 0) & 0xFF), r = 0;
    if (ch < 128) {
        if (isupper(ch)) r |= 1;
        if (islower(ch)) r |= 2;
        if (isdigit(ch)) r |= 4;
        if (isspace(ch)) r |= 8;
        if (ispunct(ch)) r |= 16;
        if (iscntrl(ch)) r |= 32;
        if (isxdigit(ch) && !isdigit(ch)) r |= 64;
        if (ch == ' ') r |= 128;
    }
    iop_ret(c, (uint32_t)r);
}

/* libsd sceSdGetSwitch: ENDX (0x17) is the sound processor's, the others are what was written (the core's answer) */
static void b_get_switch(IopCpu *c)
{
    static IopFn real;
    uint32_t e = iop_arg(c, 0) & 0xFFFF;
    if (!real) real = iop_rt_builtin("libsd", 8, 0);
    if (e >> 8 == 0x17) iop_ret(c, hle_spu2_endx(e & 1));
    else real(c);
}

/* thbase 28, iCancelWakeupThread: as 27 */
static void b_icancel_wakeup(IopCpu *c)
{
    static IopFn real;
    if (!real) real = iop_rt_builtin("thbase", 27, 0);
    real(c);
}

static const struct { const char *lib; unsigned num; IopFn fn; } binds[] = {
    {"modload", 8, b_start_module}, {"modload", 10, b_load_buffer}, {"modload", 16, b_module_ids}, {"modload", 17, b_module_status},
    {"loadcore", 7, b_release_lib}, {"sysclib", 8, b_ctype},
    {"thbase", 34, b_get_system_time}, {"thbase", 28, b_icancel_wakeup}, {"thbase", 10, b_terminate}, {"thbase", 22, b_refer_thread},
    {"sifcmd", 15, b_sif_bind}, {"sifcmd", 16, b_sif_call}, {"sifcmd", 24, b_sif_remove}, {"sifcmd", 25, b_sif_remove},
    {"libsd", 8, b_get_switch}, {"libsd", 14, b_pitch2note}, {"libsd", 15, b_procbatch}, {"libsd", 16, b_procbatch},
    {"libsd", 30, b_stop_trans}, {"libsd", 31, b_stop_trans}, {"libsd", 32, b_effect_mode}, {"libsd", 33, b_effect_mode},
};

void scar_iop_init(void)
{
    IopRt *rt = iop();
    for (size_t k = 0; k < sizeof binds / sizeof binds[0]; k++)
        if (iop_rt_bind(rt, binds[k].lib, binds[k].num, binds[k].fn) != 0) {
            LOG("SCAR IOP: FATAL cannot bind %s #%u\n", binds[k].lib, binds[k].num);
            hle_exit(3);
        }
    for (int i = 0; hle_iop_modules[i].file; i++) {
        const IopModule *m = hle_iop_modules[i].mod;
        if (i >= MAX_TRANSLATED || (m->base & 255) || iop_rt_alloc(rt, m->image_size, 2, m->base) != m->base) {
            LOG("SCAR IOP: FATAL %s: its address %05x is not free (two modules generated for one place?)\n",
                hle_iop_modules[i].file, m->base);
            hle_exit(3);
        }
        reserved[i] = 1;
        LOG("SCAR IOP: %05x-%05x reserved for %s\n", m->base, m->base + m->image_size, hle_iop_modules[i].file);
    }
}

void scar_iop_report(void)
{
    ScarIopMem m;
    IopRt *rt = hle_iop_rt_handle();
    if (!rt) return;
    scar_iop_mem(rt, &m);
    LOG("SCAR IOP: %d modules, heap: %u of %u bytes free (largest %u, %d blocks), %u allocs, %u frees, %u queries\n", nmods, m.free,
        m.total, m.max_free, m.blocks, n_alloc, n_free, n_query);
    LOG("SCAR IOP: sceCdReadIOPm %llu calls, %llu sectors; sceSifGetOtherData %llu calls, %llu bytes; clock moved by polling: %llu us\n",
        (unsigned long long)cd_iop_reads, (unsigned long long)cd_iop_sectors, (unsigned long long)other_reads,
        (unsigned long long)other_bytes, (unsigned long long)poll_us);
    for (int k = 0; k < U_COUNT; k++)
        if (u_count[k]) LOG("SCAR IOP: UNSUPPORTED %s: %u time(s)\n", u_name[k], u_count[k]);
}
