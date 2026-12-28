/* iop_test.c - src/scar_iop.c, the translated modules and the disc map on the core's own units (hle_iop_rt.c, hle_disc.c
 * with core-edits/iop.json applied, hle_spu2.c, iop_rt*.c). Run by Test-Iop.ps1.
 *   iop_test disc  ISO DISCDIR [quiet]     sectors and files through the map against the image
 *   iop_test iop   ISO DISCDIR             heap, module identification, clock poll, the three modules booted */
#include <stdlib.h>
#include "hle.h"
#include "scar_iop.h"
#define TS_FREE IOP_TS_FREE            /* (as scar_iop.c) */
#define TS_DORMANT IOP_TS_DORMANT
#define TS_READY IOP_TS_READY
#define TS_RUN IOP_TS_RUN
#define TS_WAIT IOP_TS_WAIT
#include "iop_rt_int.h"

extern char t_log[];
extern size_t t_log_n;
extern int t_quiet, t_opens;
extern uint32_t t_intr_fn, t_intr_a0;
static int checks, fails;
#define CHECK(x, ...) do { checks++; if (!(x)) { fails++; printf("FAIL %d: %s: ", __LINE__, #x); printf(__VA_ARGS__); printf("\n"); } } while (0)

static R5900Ctx C;
#define HOOKS(X) X(scar_sifLoadModuleBuffer) X(scar_sifLoadModule) X(scar_sifSearchModuleByName) X(scar_sifStopModule) \
    X(scar_sifUnloadModule) X(scar_sifAllocIopHeap) X(scar_sifFreeIopHeap) X(scar_sifQueryMemSize) \
    X(scar_sifQueryMaxFreeMemSize) X(scar_sifQueryTotalFreeMemSize) X(scar_sifQueryBlockTopAddress) \
    X(scar_sifQueryBlockSize) X(scar_sifLoadIopHeap) X(scar_cdReadIOPm) X(scar_sifGetOtherData) X(sceCdCallback)
#define D(n) HLE_FN(n);
HOOKS(D)
static uint32_t call(void (*fn)(R5900Ctx *), uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    uint32_t v[4] = {a, b, c, d};
    for (int i = 0; i < 4; i++) C.r[4 + i].d[0] = (uint64_t)(int64_t)(int32_t)v[i];
    fn(&C);
    return (uint32_t)C.r[2].d[0];
}
#define EE(n, ...) call(hle_fn_##n, __VA_ARGS__)

static FILE *iso;
static void iso_read(uint32_t lsn, uint32_t n, void *d)
{
    _fseeki64(iso, (int64_t)lsn * 2048, SEEK_SET);
    if (fread(d, 2048, n, iso) != n) { printf("FAIL: iso read %u\n", lsn); exit(1); }
}

/* ------------------------------------------------------------------ disc */
static uint32_t rnd(void) { static uint32_t s = 21111; s ^= s << 13; s ^= s >> 17; return s ^= s << 5; }

static void test_disc(int quiet)
{
    static uint8_t a[64 * 2048], b[64 * 2048];
    static const char *const names[] = {"cdrom0:\\SOUND.RCF;1", "cdrom0:\\CEMENT.RCF;1", "cdrom0:\\MOVIES.RCF;1",
                                        "cdrom0:\\SLUS_211.11;1", "cdrom0:\\irx\\audio.irx;1", "cdrom0:\\SYSTEM.CNF;1"};
    int bad = 0, n_read = 0, opens0 = t_opens;
    for (int i = 0; i < 3000; i++) {
        uint32_t n = 1 + rnd() % 64, lsn = i < 64 ? (uint32_t)i * 62 : rnd() % (1851088 - 64);
        int r = quiet ? hle_disc_read_lsn_quiet(lsn, n, a) : hle_disc_read_lsn(lsn, n, a);
        iso_read(lsn, n, b);
        n_read += (int)n;
        if (r != 0 || memcmp(a, b, n * 2048u)) { if (bad++ < 5) printf("  sectors %u + %u differ (r %d)\n", lsn, n, r); }
    }
    CHECK(bad == 0, "%d of 3000 requests", bad);
    for (int k = 0; k < 6; k++) {
        uint32_t lsn, size, sz2 = 0;
        CHECK(hle_disc_lookup(names[k], &lsn, &size), "%s", names[k]);
        int fd = hle_disc_open(names[k], &sz2);
        CHECK(fd >= 0 && sz2 == size, "%s fd %d", names[k], fd);
        bad = 0;
        for (int i = 0; i < 200; i++) {                       /* unaligned, the last one over the end */
            uint32_t off = i == 199 ? size - 20 : rnd() % size, n = 1 + rnd() % 4000, want = n < size - off ? n : size - off;
            int64_t r = hle_disc_read_fd(fd, off, a, n);
            iso_read(lsn + off / 2048, 3, b);
            if (r != (int64_t)want || memcmp(a, b + off % 2048, want)) bad++;
        }
        CHECK(bad == 0, "%s: %d of 200 reads", names[k], bad);
    }
    CHECK(hle_disc_open("cdrom0:\\IRX\\DEV9.IRX;1", NULL) < 0, "a file that is not on the disc opened");
    CHECK(hle_disc_read_lsn(1851088, 1, a) != 0, "a sector past the image was read");
    printf("disc (%s reads): %d sectors in 3000 requests, 1200 file reads; files opened by the core: %d\n",
           quiet ? "quiet" : "normal", n_read, t_opens - opens0);
}

/* ------------------------------------------------------------------ IOP */
#define EE_BUF 0x00500000u
static int log_has(const char *s) { return strstr(t_log, s) != NULL; }

static uint32_t file_to_iop(const char *path, uint32_t *size)     /* as the game: IOP heap block, sceCdReadIOPm */
{
    uint32_t lsn;
    if (!hle_disc_lookup(path, &lsn, size)) { CHECK(0, "%s", path); return 0; }
    uint32_t ns = (*size + 2047) / 2048, a = EE(scar_sifAllocIopHeap, ns * 2048, 0, 0, 0);
    CHECK(a != 0, "no IOP memory for %s", path);
    sw_(EE_BUF, 0);                                           /* sceCdRMode: 2048-byte sectors */
    CHECK(EE(scar_cdReadIOPm, lsn, ns, a, EE_BUF) == 1, "sceCdReadIOPm %s", path);
    return a;
}

static int32_t load_buffer(const char *path, int32_t *res)
{
    uint32_t size, a = file_to_iop(path, &size);
    sw_(EE_BUF + 0x100, 0x5555);
    int32_t id = (int32_t)EE(scar_sifLoadModuleBuffer, a, 0, 0, EE_BUF + 0x100);
    *res = (int32_t)gw(EE_BUF + 0x100);
    CHECK((int32_t)EE(scar_sifFreeIopHeap, a, 0, 0, 0) == 0, "free %s", path);
    return id;
}

static void frames(int n)
{
    for (int i = 0; i < n; i++) { hle_vtime += EE_HZ / 60; hle_frame++; hle_iop_rt_vblank(); }
}

static void test_heap(IopRt *rt)
{
    uint32_t max0 = EE(scar_sifQueryMaxFreeMemSize, 0, 0, 0, 0), tot0 = EE(scar_sifQueryTotalFreeMemSize, 0, 0, 0, 0);
    CHECK(EE(scar_sifQueryMemSize, 0, 0, 0, 0) == 0x200000, "memory size");
    CHECK(max0 == tot0 && max0 == 0x1FE000 - 0xEF00, "max %x total %x", max0, tot0);
    /* the game's own sum on the answer (425b38): -32768 - 20481, rounded up to 2048 */
    int32_t want = ((int32_t)max0 - 32768 - 20481 + 2047) & ~2047;
    CHECK(want > 0 && want < 0x200000, "the game's buffer would be %d", want);
    CHECK((((0 - 32768 - 20481) + 2047) & ~2047) < 0, "the old failure: free = 0 gives a negative size");
    uint32_t a = EE(scar_sifAllocIopHeap, 1000, 0, 0, 0), b = EE(scar_sifAllocIopHeap, 0x10000, 0, 0, 0), d = EE(scar_sifAllocIopHeap, 0x300, 0, 0, 0);
    CHECK(a >= 0xEF00 && b >= a + 1024 && d >= b + 0x10000, "%x %x %x: over a module or each other", a, b, d);
    CHECK(EE(scar_sifQueryTotalFreeMemSize, 0, 0, 0, 0) == tot0 - 0x400 - 0x10000 - 0x300, "total after three blocks");
    CHECK(EE(scar_sifQueryBlockTopAddress, b + 0x1234, 0, 0, 0) == b, "block top");
    CHECK(EE(scar_sifQueryBlockSize, b + 0x1234, 0, 0, 0) == 0x10000, "block size");
    CHECK(EE(scar_sifFreeIopHeap, b, 0, 0, 0) == 0, "free");
    CHECK(EE(scar_sifQueryBlockTopAddress, b + 0x1234, 0, 0, 0) == (b | 0x80000000u), "a free block has bit 31");
    CHECK(EE(scar_sifQueryMaxFreeMemSize, 0, 0, 0, 0) == max0 - 0x400 - 0x10000 - 0x300, "largest block");
    CHECK((int32_t)EE(scar_sifFreeIopHeap, b, 0, 0, 0) < 0, "double free accepted");
    CHECK((int32_t)EE(scar_sifFreeIopHeap, 0x1000, 0, 0, 0) < 0, "a module's memory was freed");
    CHECK(EE(scar_sifAllocIopHeap, 0x200000, 0, 0, 0) == 0, "2 MB allocated");
    CHECK(log_has("UNSUPPORTED IOP heap exhausted") && log_has("UNSUPPORTED free of an IOP address"), "refusals not logged");
    EE(scar_sifFreeIopHeap, a, 0, 0, 0);
    EE(scar_sifFreeIopHeap, d, 0, 0, 0);
    CHECK(EE(scar_sifQueryMaxFreeMemSize, 0, 0, 0, 0) == max0 && rt->st.mem_used == 0xEF00 - 0x1000, "leak");
    printf("heap: largest free block at boot %u bytes, the game's buffer %d bytes\n", max0, want);
}

static void test_identify(void)
{
    static const struct { const char *f, *name; int kind; } t[] = {
        {"AUDIO", "audio", SCAR_IRX_TRANSLATED}, {"CORE", "CoreServer", SCAR_IRX_TRANSLATED}, {"SDRDRV", "sdr_driver", SCAR_IRX_TRANSLATED},
        {"LIBSD", "Sound_Device_Library", SCAR_IRX_HLE}, {"SIO2MAN", "sio2man", SCAR_IRX_HLE}, {"PADMAN", "padman", SCAR_IRX_HLE},
        {"MCMAN", "mcman", SCAR_IRX_HLE}, {"MCSERV", "mcserv", SCAR_IRX_HLE}};
    static uint8_t b[128 * 2048];
    ScarIrx x;
    for (int i = 0; i < 8; i++) {
        char p[64];
        uint32_t lsn, size;
        snprintf(p, sizeof p, "cdrom0:\\IRX\\%s.IRX;1", t[i].f);
        CHECK(hle_disc_lookup(p, &lsn, &size), "%s", p);
        memset(b, 0xEE, sizeof b);                            /* what follows the file in memory must not matter */
        CHECK(hle_disc_read_fd(hle_disc_open(p, NULL), 0, b, size) == size, "%s", p);
        int k = scar_iop_identify(b, sizeof b, &x);
        CHECK(k == t[i].kind && !strcmp(x.name, t[i].name) && x.file_size == size, "%s: kind %d name %s size %u/%u", p, k, x.name, x.file_size, size);
        printf("identify: %-8s \"%s\" v%x.%02x, %u bytes in memory, md5 %s\n", t[i].f, x.name, x.version >> 8, x.version & 255, x.mem_size, x.md5);
        if (i == 0) {
            b[0x200] ^= 1;
            CHECK(scar_iop_identify(b, sizeof b, &x) == SCAR_IRX_MISMATCH, "a changed AUDIO.IRX was taken for the translated one");
            b[0x200] ^= 1;
            CHECK(scar_iop_identify(b, size / 2, &x) == SCAR_IRX_BAD, "half a file was accepted");
            for (uint32_t q = 0; q + 6 < size; q++) if (!memcmp(b + q, "audio", 6)) b[q] = 'x';
            CHECK(scar_iop_identify(b, sizeof b, &x) == SCAR_IRX_UNKNOWN, "a renamed module was accepted (%s)", x.name);
        }
    }
    CHECK(scar_iop_identify((const uint8_t *)"not an elf", 10, &x) == SCAR_IRX_BAD, "text accepted");
}

/* a hand-made module whose start calls AUDIO.IRX's own 84 us wait */
extern const IopModule scar_iop_audio;
static uint64_t poll_from, poll_to;
static void poll_entry(IopCpu *c)
{
    poll_from = iop_rt_now_us(c->rt);
    c->r[29] -= 64;
    scar_iop_audio.fn_at(0x25F0)(c);
    c->r[29] += 64;
    poll_to = iop_rt_now_us(c->rt);
    c->r[2] = 0;
}
static IopFn poll_fn_at(uint32_t a) { return a == 0x180000 ? poll_entry : 0; }
static const uint32_t poll_image[4];
static const IopModule poll_mod = {"polltest", 1, "-", 0x180000, 256, 16, 0x180000, 0, poll_image, 0, 0, 0, poll_fn_at};

static uint32_t rpc(uint32_t sid, uint32_t fno, uint32_t *w, uint32_t ssize, uint32_t rsize)
{
    static uint8_t recv[4096];
    int r = hle_iop_rt_call(sid, fno, w, ssize, recv, rsize);
    CHECK(r == 0, "RPC %08x fno %x: %d", sid, fno, r);
    memcpy(w, recv, rsize);
    return w[0];
}

static void test_boot(IopRt *rt)
{
    static const char *const order[] = {"SIO2MAN", "PADMAN", "MCMAN", "MCSERV", "LIBSD", "SDRDRV", "AUDIO", "CORE"};
    int32_t ids[8], res;
    hle_verbose = 1;
    for (int i = 0; i < 8; i++) {
        char p[64];
        snprintf(p, sizeof p, "cdrom0:\\IRX\\%s.IRX;1", order[i]);
        ids[i] = load_buffer(p, &res);
        CHECK(ids[i] > 0 && res == (i == 5 ? 2 : 0), "%s: id %d, start result %d", order[i], ids[i], res);
    }
    CHECK(load_buffer("cdrom0:\\IRX\\SDRDRV.IRX;1", &res) > 0 && res == 1, "a second load of SDRDRV: result %d", res);
    CHECK(load_buffer("cdrom0:\\IRX\\AUDIO.IRX;1", &res) > 0 && res == 1, "a second load of AUDIO: result %d", res);
    strcpy(gptr(EE_BUF, 32), "sdr_driver");
    CHECK((int32_t)EE(scar_sifSearchModuleByName, EE_BUF, 0, 0, 0) == ids[5], "sdr_driver not found");
    hle_verbose = 0;
    CHECK(rt->nmods == 3, "%d translated modules resident", rt->nmods);
    CHECK(rt->st.imports_unresolved == 0, "%u imports without an implementation", rt->st.imports_unresolved);
    frames(3);
    CHECK(rt->nbinds < IOP_MAX_BINDS, "binds");

    /* the clock poll, in the translated code itself */
    int r = iop_rt_load(rt, &poll_mod, 0, 0, 20);
    CHECK(r == 0 && poll_to - poll_from >= 84 && poll_to - poll_from <= 100, "result %d, the 84 us wait took %llu us", r, (unsigned long long)(poll_to - poll_from));
    printf("clock poll: AUDIO's 84 us wait ended after %llu us of IOP time\n", (unsigned long long)(poll_to - poll_from));

    CHECK((int32_t)EE(scar_sifSearchModuleByName, 0, 0, 0, 0) < 0, "an empty name was found");
    strcpy(gptr(EE_BUF, 32), "audio");
    CHECK((int32_t)EE(scar_sifSearchModuleByName, EE_BUF, 0, 0, 0) == ids[6], "audio not found");
    CHECK((int32_t)EE(scar_sifStopModule, (uint32_t)ids[6], 0, 0, 0) < 0 && (int32_t)EE(scar_sifUnloadModule, (uint32_t)ids[6], 0, 0, 0) < 0, "audio stopped");
    uint32_t f0 = EE(scar_sifQueryTotalFreeMemSize, 0, 0, 0, 0);
    CHECK((int32_t)EE(scar_sifUnloadModule, (uint32_t)ids[2], 0, 0, 0) == ids[2] && EE(scar_sifQueryTotalFreeMemSize, 0, 0, 0, 0) > f0 + 90000, "mcman's memory not given back");

    /* the sound remote (SDRDRV): the commands the game sends at 242324 */
    uint32_t w[1024] = {0};
    rpc(0x80000701, 0x8000, w, 64, 64);
    memset(w, 0, sizeof w); w[1] = 0x980; w[2] = 0x3FFF;
    rpc(0x80000701, 0x8010, w, 64, 64);
    CHECK(rt->sd.cparam[0][9] == 0x3FFF, "SetParam MVOLL: %x", rt->sd.cparam[0][9]);
    memset(w, 0, sizeof w); w[1] = 0x1D00; w[2] = 0x1FFFFF;
    rpc(0x80000701, 0x8050, w, 64, 64);
    CHECK(rt->sd.addr[0][0x1D] == 0x1FFFFF, "SetAddr EEA: %x", rt->sd.addr[0][0x1D]);

    /* AUDIO's two servers: init as 6ed880 / 6ed940 build it (buffer sizes and the SPU address are test values) */
    memset(w, 0, sizeof w);
    w[0] = 326; w[2] = 0x8000; w[3] = 0x4000; w[4] = 0x4000; w[5] = 0x400; w[6] = 1; w[7] = 0x6000; w[8] = 0x400;
    uint32_t used0 = rt->st.mem_used, dma0 = rt->st.sd_dma_bytes;
    CHECK(rpc(0x11, 0, w, 64, 64) == 1, "server 0x11 init answered %x", w[0]);
    CHECK(rt->st.mem_used == used0 + 0x8000 + 0x4000 + 0x4000 + 0x400, "its four buffers: %u bytes", rt->st.mem_used - used0);
    CHECK(rt->st.sd_dma_bytes == dma0 + 0x400, "SPU upload: %u bytes", rt->st.sd_dma_bytes - dma0);
    memset(w, 0, sizeof w);
    w[0] = 326; w[1] = 60000; w[2] = 9; w[3] = w[1];
    w[4] = 0x100; w[5] = 0x100; w[6] = 0x100;
    uint32_t th0 = rt->st.threads;
    CHECK(rpc(0x12, 0, w, 64, 64) == 1, "server 0x12 init answered %x", w[0]);
    CHECK(rt->st.threads == th0 + 1, "no update thread");
    uint32_t runs0 = 0, runs1 = 0;
    for (int t = 0; t < IOP_MAX_THREADS; t++) if (rt->th[t].state != 0 && rt->th[t].prio == 9) runs0 = rt->th[t].runs;
    frames(60);
    for (int t = 0; t < IOP_MAX_THREADS; t++) if (rt->th[t].state != 0 && rt->th[t].prio == 9) runs1 = rt->th[t].runs;
    CHECK(runs1 - runs0 >= 14 && runs1 - runs0 <= 18, "the 60 ms thread ran %u times in 1 s", runs1 - runs0);
    memset(w, 0, sizeof w);
    rpc(0x12, 0x10, w, 1024, 256);
    frames(2);

    /* CORE's server: version, then the module count and a module's status through modload 16 / 17 */
    memset(w, 0, sizeof w);
    printf("CoreServer: version answer %08x\n", rpc(0x07891A0A, 0, w, 64, 64));
    memset(w, 0, sizeof w);
    rpc(0x07891A0A, 4, w, 64, 64);
    printf("CoreServer: module list answer %08x %08x %08x %08x\n", w[0], w[1], w[2], w[3]);
    /* 5: EE -> IOP copy */
    uint32_t dst = EE(scar_sifAllocIopHeap, 4096, 0, 0, 0);
    for (uint32_t i = 0; i < 4096; i++) sb_(EE_BUF + 0x1000 + i, (uint8_t)(i * 7));
    memset(w, 0, sizeof w); w[0] = EE_BUF + 0x1000; w[1] = dst; w[2] = 4096;
    rpc(0x07891A0A, 5, w, 64, 64);
    CHECK(!memcmp(iop_rt_mem(rt) + dst, gptr(EE_BUF + 0x1000, 4096), 4096), "CoreServer copy EE -> IOP");
    /* and back: sceSifGetOtherData */
    CHECK(EE(scar_sifGetOtherData, 0, dst, EE_BUF + 0x3000, 4096) == 0 && !memcmp(gptr(EE_BUF + 0x3000, 4096), gptr(EE_BUF + 0x1000, 4096), 4096), "IOP -> EE");
    CHECK((int32_t)EE(scar_sifGetOtherData, 0, 0x1FFF00, EE_BUF, 4096) < 0, "a read past IOP memory");

    /* refusals: the driver's own memory, a module nobody can run, a module that is not on the disc */
    uint32_t lsn, size;
    hle_disc_lookup("cdrom0:\\IRX\\AUDIO.IRX;1", &lsn, &size);
    CHECK(EE(scar_cdReadIOPm, lsn, 5, 0x1000, 0) == 0 && log_has("over a translated module"), "a disc read over the driver was accepted");
    memset(iop_rt_mem(rt) + dst, 0, 4096);
    CHECK((int32_t)EE(scar_sifLoadModuleBuffer, dst, 0, 0, 0) < 0, "zeros loaded as a module");
    strcpy(gptr(EE_BUF, 64), "cdrom0:\\IRX\\DEV9.IRX;1");
    CHECK((int32_t)EE(scar_sifLoadModule, EE_BUF, 0, 0, 0) == -203, "a missing file loaded");
    strcpy(gptr(EE_BUF, 64), "cdrom0:\\IRX\\MCMAN.IRX;1");
    CHECK((int32_t)EE(scar_sifLoadModule, EE_BUF, 0, 0, EE_BUF + 0x100) > 0, "load by path");
    /* the callback of sceCdCallback runs and stays registered */
    EE(sceCdCallback, 0x123456, 0, 0, 0);
    CHECK(EE(scar_cdReadIOPm, lsn, 2, dst, 0) == 1 && t_intr_fn == 0x123456 && t_intr_a0 == 1 && EE(sceCdCallback, 0, 0, 0, 0) == 0x123456, "CD callback");
    CHECK(rt->st.unimpl_calls == 0, "%u calls of unimplemented imports", rt->st.unimpl_calls);
    CHECK(!log_has("untranslatable") && !log_has("no translated function"), "translated code went astray");
}

int main(int argc, char **argv)
{
    if (argc < 4) return 2;
    char d[600], m[600], i[600];
    setvbuf(stdout, NULL, _IONBF, 0);
    iso = fopen(argv[2], "rb");
    if (!iso) { printf("FAIL: cannot open the image\n"); return 2; }
    snprintf(d, sizeof d, "%s/disc", argv[3]);
    snprintf(m, sizeof m, "%s/discmap.txt", argv[3]);
    snprintf(i, sizeof i, "%s/iso_meta.bin", argv[3]);
    hle_disc_add_override("DISC.ISO", argv[2]);
    if (!hle_disc_init(d, m, i)) { printf("FAIL: hle_disc_init\n"); return 2; }
    if (!strcmp(argv[1], "disc")) test_disc(argc > 4);
    else {
        hle_iop_rt_init();
        scar_iop_init();
        IopRt *rt = hle_iop_rt_handle();
        test_heap(rt);
        test_identify();
        test_boot(rt);
        scar_iop_report();
        iop_rt_report_threads(rt);
    }
    printf("%s: %d checks, %d failed\n", argv[1], checks, fails);
    return fails != 0;
}
