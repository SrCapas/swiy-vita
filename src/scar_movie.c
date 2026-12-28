/* scar_movie.c - the game's movies. The game reads the .rmv files, plays their sound and keeps the time by itself; what is missing here is the PS2's image
 * unit (IPU), which turns each picture's data into pixels. The game talks to it in one small class, replaced here as a whole:
 *
 *   0x625500 start(this, to, bytes)   the next picture wanted, as macroblocks of 16 x 16 pixels in a row, 1024 bytes each
 *   0x625280 poll(this)               this+12: 0 free, 1 asked, 3 being made, 4 the movie is over (code 000001B1), 5 error
 *   0x6254a0 feed(this, from, bytes)  a piece of the file (256 KB), any number of pictures, cut anywhere
 *   0x6254e0 fed()                    1: that piece is used up, the next may come
 *   0x625550 reset(this)
 *
 *   0x391870                          the player's wait for a picture's time: it asks the sound and the movie (0x626f70) again and again, about a thousand times
 *                                     a picture. Those rounds cost the Vita more time than the PS2: the movies with much to ask ran at 14 to 20 pictures
 *                                     a second. From the third round on the thread sleeps ASLEEP us in each (`--movie-sleep 0`: as before)
 *
 * The pictures are made by scar_rmv.c, up to AHEAD of them before the game asks: it then finds them ready. On the Vita by two threads, on the cores 1 and 2,
 * straight into textures that are shown as they are while a movie plays (`--gfx 0`: the PS2's own way to the screen is not followed); on the PC at once,
 * into the game's memory when asked for, so that its own drawing shows them.
 * `--movies 0`: as before, black. Written against the interfaces of PS2RC (SandstoneDev). */
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "scar_rmv.h"
#include "scar_movie.h"
#include "scar_beside.h"
#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/gxm.h>
#endif

#define WIDTH 640
#define TALLEST 448
#ifdef __vita__
#define ACROSS_ 864
#else
#define ACROSS_ WIDTH
#endif
#define LEAST (64 * 1024)                                             /* no picture of the disc is longer than 50,000 bytes */
#define PIECE (256 * 1024)
#define AHEAD 4                                                       /* pictures asked for and not yet taken by the game, at most */
#define SLOTS (AHEAD + 3)                                             /* and the one that is shown, and two that the GPU may still read */
static uint8_t data[PIECE + LEAST + 16];
static uint32_t from, till;                                           /* the unread part of data */
static uint32_t seen;                                                 /* no picture ends in the first `seen` unread bytes */
static uint32_t next, next_n;                                         /* a piece that waits for its place */
/* the pictures in their order, each in the slot of its number: the game waits for `asked`, the workers have those before `queued` */
static struct { uint8_t in[LEAST + SCAR_RMV_BEHIND]; uint32_t n; uint32_t *to; int h, good, made; } slot[SLOTS];
static uint32_t asked, queued;
static int height, dropping;                                          /* of this movie, 0 = not known yet; what is queued is not wanted any more */
static int on = 1;
static int asleep = 500;                                              /* us a round of the player's wait */
static int waiting, rounds;                                           /* the thread that is in it, and its rounds so far */
static uint64_t n_rounds, n_sleeps;
static uint64_t n_pictures, n_bad, n_ready;

static uint8_t *ram(uint32_t a) { return hle_ram + (a & (HLE_RAM_SIZE - 1)); }
static void put(uint32_t a, uint32_t v) { memcpy(ram(a), &v, 4); }

int scar_movie_option(const char *name, const char *v)
{
    if (!strcmp(name, "--movies")) on = atoi(v);
    else if (!strcmp(name, "--movie-sleep")) asleep = atoi(v);
    else return 0;
    return 1;
}

static void make(uint32_t k)
{
    slot[k].good = !__atomic_load_n(&dropping, __ATOMIC_ACQUIRE) && scar_rmv_picture(slot[k].in, slot[k].n, WIDTH, slot[k].h, slot[k].to, ACROSS_);
    __atomic_store_n(&slot[k].made, 1, __ATOMIC_RELEASE);
}

#ifdef __vita__
/* each picture with the black around it that a 16:9 screen shows of a 4:3 one */
#define ACROSS ACROSS_                                                 /* 640 x (16:9) / (4:3) = 853, and the rows start at a multiple of 8 */
#define LEFT ((ACROSS - WIDTH) / 2)
static SceGxmTexture pic[SLOTS];
static uint32_t *pixels[SLOTS];
static int ready = -1;                                                /* made, shown when the game asks for the next: it has just taken this one */
static int shown = -1, shown_h = TALLEST;
static SceUID go = -1;
static uint32_t job;                                                  /* the next picture a worker takes */
static double ms_all[2], ms_most[2];
static int worker(SceSize n, void *a)
{
    const int me = n == sizeof(int) ? *(int *)a & 1 : 0;
    for (;;) {
        if (sceKernelWaitSema(go, 1, NULL) < 0) return 0;
        const uint32_t k = __atomic_fetch_add(&job, 1, __ATOMIC_ACQ_REL) % SLOTS;
        const SceInt64 t = sceKernelGetProcessTimeWide();
        make(k);
        const double ms = (sceKernelGetProcessTimeWide() - t) / 1000.0;
        ms_all[me] += ms;
        if (ms > ms_most[me]) ms_most[me] = ms;
    }
}
static int up(void)
{
    static int state;
    if (state) return state > 0;
    state = -1;
    const size_t one = ACROSS * TALLEST * 4, all = (SLOTS * one + 0xFFFFF) & ~(size_t)0xFFFFF;
    void *p = NULL;
    SceUID b = sceKernelAllocMemBlock("scar_movie", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, all, NULL);
    if (b < 0) b = sceKernelAllocMemBlock("scar_movie", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, all, NULL);
    if (b < 0 || sceKernelGetMemBlockBase(b, &p) < 0 || sceGxmMapMemory(p, all, SCE_GXM_MEMORY_ATTRIB_READ) < 0) {
        LOG("MOVIE: no memory for the pictures (%08x): black\n", (unsigned)b);
        return 0;
    }
    memset(p, 0, all);
    for (int k = 0; k < SLOTS; k++) {
        pixels[k] = (uint32_t *)((uint8_t *)p + k * one);
        sceGxmTextureInitLinear(&pic[k], pixels[k], SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, ACROSS, TALLEST, 0);
        sceGxmTextureSetMinFilter(&pic[k], SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetMagFilter(&pic[k], SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetUAddrMode(&pic[k], SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmTextureSetVAddrMode(&pic[k], SCE_GXM_TEXTURE_ADDR_CLAMP);
    }
    go = sceKernelCreateSema("scar_movie_go", 0, 0, SLOTS, NULL);
    int n = 0;
    for (int me = 0; me < 2 && go >= 0; me++) {
        const SceUID th = sceKernelCreateThread("scar_movie", worker, 0x10000100, 0x10000, 0, me ? SCE_KERNEL_CPU_MASK_USER_1 : SCE_KERNEL_CPU_MASK_USER_2, NULL);
        if (th >= 0 && sceKernelStartThread(th, sizeof me, &me) >= 0) n++;
    }
    if (!n) { LOG("MOVIE: no thread of its own (%08x): black\n", (unsigned)go); return 0; }
    LOG("MOVIE: the pictures are made by %d threads, %d ahead\n", n, AHEAD);
    state = 1;
    return 1;
}
static void clean(void) { for (int k = 0; k < SLOTS; k++) memset(pixels[k], 0, ACROSS * TALLEST * 4); }
static void give(uint32_t k)
{
    slot[k].to = pixels[k] + (TALLEST - height) / 2 * ACROSS + LEFT;
    sceKernelSignalSema(go, 1);
}
static void begin(void) { if (ready >= 0) { shown = ready; shown_h = height; } }
static void finish(uint32_t k, uint32_t to) { (void)to; ready = (int)k; }
static void rest(void) { sceKernelDelayThread(500); }
static void told_times(void)
{
    const double most = ms_most[0] > ms_most[1] ? ms_most[0] : ms_most[1];
    LOG("MOVIE: %.1f ms of a core each, %.1f the most\n", (ms_all[0] + ms_all[1]) / (double)(n_pictures ? n_pictures : 1), most);
}
int scar_movie_tex(uintptr_t *t, float uv[4])
{
    if (shown < 0) return 0;
    *t = (uintptr_t)&pic[shown];
    /* what the picture looks like on a television: 640 x h of a 4:3 screen of 448 lines (prologue_wide, 320 lines: of a 16:9 one). As large as it fits */
    const float wide = 16.0f / 9, is = (shown_h == 320 ? wide : 4.0f / 3) * TALLEST / (float)shown_h;
    const float w = is < wide ? WIDTH * wide / is : WIDTH, h = is < wide ? (float)shown_h : (float)shown_h * is / wide;
    uv[0] = 0.5f - w / 2 / ACROSS; uv[2] = 0.5f + w / 2 / ACROSS;
    uv[1] = 0.5f - h / 2 / TALLEST; uv[3] = 0.5f + h / 2 / TALLEST;
    return 1;
}
#else
static uint32_t flat[SLOTS][WIDTH * TALLEST];
static int shown = -1;
static int up(void) { return 1; }
static void clean(void) {}
static void give(uint32_t k) { slot[k].to = flat[k]; make(k); }
static void begin(void) {}
static void finish(uint32_t k, uint32_t to)
{
    uint8_t *o = ram(to);
    for (int y = 0; y < slot[k].h; y += 16)
        for (int x = 0; x < WIDTH; x += 16)
            for (int l = 0; l < 16; l++, o += 64) memcpy(o, flat[k] + (y + l) * WIDTH + x, 64);
    hle_ram_wrote(ram(to), (uint32_t)slot[k].h * WIDTH * 4);
    shown = 1;
}
static void rest(void) {}
static void told_times(void) {}
int scar_movie_tex(uintptr_t *t, float uv[4]) { (void)t; (void)uv; return 0; }

#endif

static void take(void)                                                /* the waiting piece, when there is room */
{
    if (!next_n || till - from >= LEAST) return;
    memmove(data, data + from, till - from);
    till -= from;
    from = 0;
    memcpy(data + till, ram(next), next_n);
    till += next_n;
    next_n = 0;
}
static int over(void) { return till - from >= 4 && !memcmp(data + from, "\0\0\1\xB1", 4); }

/* the pictures that are there whole go to the workers */
static void fill(void)
{
    while (height && queued - asked < AHEAD) {
        take();
        const uint32_t have = till - from, back = seen > 3 ? seen - 3 : 0;
        if (have == seen || over()) return;
        uint32_t n = (uint32_t)scar_rmv_end(data + from + back, have - back);
        if (n) n += back;
        else if (have < LEAST) { seen = have; return; }               /* the disc is late */
        if (!n || n > LEAST) n = LEAST;                               /* not a picture: the game hears of it when it asks */
        const uint32_t k = queued % SLOTS;
        memcpy(slot[k].in, data + from, n);
        memset(slot[k].in + n, 0, SCAR_RMV_BEHIND);
        slot[k].n = n;
        slot[k].h = height;
        slot[k].made = 0;
        from += n;
        seen = 0;
        queued++;
        give(k);
    }
}

static void step(uint32_t self)
{
    if (gw(self + 12) == 1) {
        const uint32_t n = gw(self + 24);
        const int h = (int)(n / (WIDTH * 4));
        if (n % (WIDTH * 64) || h > TALLEST || !h || (height && h != height) || !up()) {
            LOG("MOVIE: %u bytes asked: not a picture this shows\n", (unsigned)n);
            put(self + 12, 5);
            return;
        }
        if (!height) {                                                /* a new movie: nothing is shown, nobody works */
            static int last;
            if (h != last) clean();
            height = last = h;
        }
        fill();
        if (queued == asked) {
            if (over()) { LOG("MOVIE: end code after picture %llu\n", (unsigned long long)n_pictures); put(self + 20, 0); put(self + 24, 0); put(self + 12, 4); }
            return;
        }
        if (__atomic_load_n(&slot[asked % SLOTS].made, __ATOMIC_ACQUIRE)) n_ready++;
        begin();
        put(self + 12, 3);
    }
    const uint32_t k = asked % SLOTS;
    if (gw(self + 12) == 3 && __atomic_load_n(&slot[k].made, __ATOMIC_ACQUIRE)) {
        if (slot[k].good) { n_pictures++; finish(k, gw(self + 20)); }
        else if (!n_bad++) LOG("MOVIE: a picture that makes no sense (%u bytes, options %02x)\n", (unsigned)slot[k].n, slot[k].in[0]);
        asked++;
        put(self + 20, 0);
        put(self + 24, 0);
        put(self + 12, slot[k].good ? 0 : 5);
    }
    fill();
}

void GUEST_FN(scar_movie_start)(R5900Ctx *c);
HLE_FN(scar_movie_start)
{
    if (!on) { GUEST_FN(scar_movie_start)(c); return; }
    const uint32_t self = (uint32_t)ARG(0);
    if (gw(self + 12)) return;
#ifndef __vita__
    static int told;
    if (told++ < 40) LOG("MOVIE: picture %llu wanted at %08x, %u bytes (frame %llu)\n", (unsigned long long)n_pictures, (unsigned)ARG(1), (unsigned)ARG(2), (unsigned long long)hle_frame);
#endif
    put(self + 20, (uint32_t)ARG(1));
    put(self + 24, (uint32_t)ARG(2));
    put(self + 12, 1);
    step(self);
}
void GUEST_FN(scar_movie_poll)(R5900Ctx *c);
HLE_FN(scar_movie_poll)
{
    if (!on) { GUEST_FN(scar_movie_poll)(c); return; }
    step((uint32_t)ARG(0));
}
void GUEST_FN(scar_movie_feed)(R5900Ctx *c);
HLE_FN(scar_movie_feed)
{
    if (!on) { GUEST_FN(scar_movie_feed)(c); return; }
    next = (uint32_t)ARG(1);
#ifndef __vita__
    LOG("MOVIE: fed %08x, %u bytes: %08x.. at picture %llu, frame %llu\n", (unsigned)next, (unsigned)ARG(2), (unsigned)gw(next), (unsigned long long)n_pictures, (unsigned long long)hle_frame);
#endif
    next_n = (uint32_t)ARG(2);
    if (next_n > PIECE) { LOG("MOVIE: a piece of %u bytes: cut\n", (unsigned)next_n); next_n = PIECE; }
    take();
}
void GUEST_FN(scar_movie_fed)(R5900Ctx *c);
HLE_FN(scar_movie_fed)
{
    if (!on) { GUEST_FN(scar_movie_fed)(c); return; }
    take();
    c->r[2].d[0] = !next_n;
}
void GUEST_FN(scar_movie_reset)(R5900Ctx *c);
HLE_FN(scar_movie_reset)
{
    if (!on) { GUEST_FN(scar_movie_reset)(c); return; }
    const uint32_t self = (uint32_t)ARG(0);
    __atomic_store_n(&dropping, 1, __ATOMIC_RELEASE);
    for (; asked != queued; asked++) while (!__atomic_load_n(&slot[asked % SLOTS].made, __ATOMIC_ACQUIRE)) rest();
    __atomic_store_n(&dropping, 0, __ATOMIC_RELEASE);
    if (shown >= 0) {
        LOG("MOVIE: over (reset from %08x, state %u, %u bytes unread, %u waiting); %llu pictures so far, %llu ready when asked for, %llu bad (frame %llu)\n",
            (unsigned)c->r[31].w[0], (unsigned)gw(self + 12), (unsigned)(till - from), (unsigned)next_n, (unsigned long long)n_pictures,
            (unsigned long long)n_ready, (unsigned long long)n_bad, (unsigned long long)hle_frame);
        LOG("MOVIE: %llu rounds of the player's wait so far, %llu slept\n", (unsigned long long)n_rounds, (unsigned long long)n_sleeps);
        told_times();
    }
    height = 0;
    from = till = next_n = seen = 0;
    shown = -1;
#ifdef __vita__
    ready = -1;
#endif
    *ram(self + 28) = 0;
    *ram(self + 16) = 1;
    put(self + 20, 0);
    put(self + 24, 0);
    put(self + 12, 0);
}

/* the player's wait, and what it asks in each round */
void GUEST_FN(scar_movie_wait)(R5900Ctx *c);
HLE_FN(scar_movie_wait)
{
    if (hle_in_intr || scar_beside_inside()) { GUEST_FN(scar_movie_wait)(c); return; }
    const int before = waiting, had = rounds;
    waiting = hle_cur->id;
    rounds = 0;
    GUEST_FN(scar_movie_wait)(c);
    waiting = before;
    rounds = had;
}
void GUEST_FN(scar_movie_round)(R5900Ctx *c);
HLE_FN(scar_movie_round)
{
    if (waiting && !scar_beside_inside() && !hle_in_intr && hle_cur->id == waiting) {
        n_rounds++;
        if (++rounds > 2 && asleep > 0) {
            n_sleeps++;
            hle_alarm_add(hle_vtime + (uint64_t)asleep * (EE_HZ / 1000000), 0, 0, 0, ALARM_THREAD_DELAY, hle_cur->id);
            hle_block(WK_DELAY, 0);
        }
    }
    GUEST_FN(scar_movie_round)(c);
}
