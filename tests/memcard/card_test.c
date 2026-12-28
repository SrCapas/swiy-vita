/* card_test.c - the game's own sequence of memory card calls (from the traces of 25/12/2026: a save, a load), on the core's card with the pack's
 * core-edits. The calls and their helpers come from the core's own test, mc_unit.c. Built and run by run_tests.py.
 *   card_test save|load|old|partial|other DIR      prints "PASS <mode>", or the first failed check and exits with 1 */
#define main mc_unit_main
#include "mc_unit.c"
#undef main

void (*hle_ram_written_hook)(uint32_t, uint32_t);       /* the core's test does not know these two yet */
void (*hle_ram_writing_hook)(uint32_t, uint32_t);

#define S1 "BASLUS-21111-S1"
#define SIZE 65025
void hle_fn_sceMcRename(R5900Ctx *c);

static int count(const char *name) { return mc_getdir(name, 0, -1); }
static int rename_to(const char *from, const char *to)
{
    call(hle_fn_sceMcRename, 4, 0u, 0u, str(from, 0), str(to, 1));
    return sync_res(19);
}
static void put(const char *name, uint32_t size, uint32_t seed)
{
    const int fd = mc_open(name, 0x203);
    CHECK(fd >= 0, "open %s for writing: %d", name, fd);
    fill(G_BUF, size, seed);
    for (uint32_t at = 0; at < size; at += 6144) {
        const int n = (int)(size - at < 6144 ? size - at : 6144);
        CHECK(mc_write(fd, G_BUF + at, n) == n, "write %s", name);
    }
    CHECK(mc_close(fd) == 0, "close %s", name);
}
static void is(const char *name, uint32_t size, uint32_t seed)
{
    const uint32_t want = G_BUF + 0x40000;
    const int fd = mc_open(name, 1);
    CHECK(fd >= 0, "open %s for reading: %d", name, fd);
    fill(want, size, seed);
    memset(hle_ram + G_BUF, 0, size);
    CHECK(mc_read(fd, G_BUF, (int)size) == (int)size, "read %s", name);
    CHECK(!memcmp(hle_ram + G_BUF, hle_ram + want, size), "%s came back different", name);
    CHECK(mc_close(fd) == 0, "close %s", name);
}
static void save(uint32_t seed)                            /* as the game: its folder only when it counts none */
{
    if (!count(S1)) CHECK(mc_mkdir(S1) == 0, "mkdir: \"Save failed! Check the SD card\"");
    if (count(S1 "/icon.sys")) CHECK(rename_to(S1 "/icon.sys", "~icon.sys") == 0, "icon.sys -> ~icon.sys");
    put(S1 "/list.ico", 10510, seed);
    if (!count(S1 "/~icon.sys")) put(S1 "/~icon.sys", 964, seed);
    put(S1 "/" S1, SIZE, seed);
    if (count(S1 "/~icon.sys")) CHECK(rename_to(S1 "/~icon.sys", "icon.sys") == 0, "~icon.sys -> icon.sys");
}
static void whole(uint32_t seed)
{
    CHECK(count(S1) == 1, "the save's folder is not counted");
    CHECK(count(S1 "/icon.sys") == 1, "no icon.sys: the game does not take the save");
    CHECK(count(S1 "/~icon.sys") == 0, "~icon.sys is still there");
    is(S1 "/" S1, SIZE, seed);
}
static void folder(const char *rel) { char p[1024]; snprintf(p, sizeof p, "%s/%s", card, rel); mkdir(card, 0777); CHECK(!mkdir(p, 0777), "mkdir %s", p); }
static void host_file(const char *rel, uint32_t size, uint32_t seed) { fill(G_BUF, size, seed); host_write(rel, (const char *)hle_ram + G_BUF, size); }

int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    mode = argv[1];
    snprintf(card, sizeof card, "%s", argv[2]);
    hle_ram_end = 16u << 20;
    hle_ram = calloc(1, hle_ram_end);
    hle_mc_host_dir = card;
    const char *dir = strcmp(mode, "other") ? S1 : "BESLES-99999";
    char a[64], b[64];
    snprintf(a, sizeof a, "%s/~icon.sys", dir);
    snprintf(b, sizeof b, "%s/%s", dir, dir);
    if (!strcmp(mode, "old") || !strcmp(mode, "partial") || !strcmp(mode, "other")) {      /* what an earlier version left */
        folder(dir);
        host_file(a, 964, 3);
        if (strcmp(mode, "partial")) host_file(b, SIZE, 3);
    }
    call(hle_fn_sceMcInit, 1, 0u);
    if (!strcmp(mode, "save")) {                              /* a new card, then twice over the same save */
        CHECK(count(S1) == 0, "a new card is not empty");
        for (uint32_t k = 1; k < 4; k++) { save(k); whole(k); }
        CHECK(!host_has_tmp(S1), "a temporary file was left");
        CHECK(mc_getdir(S1 "/*", 0, 24) == 5, "the list with a table: ., .. and three files");
    } else if (!strcmp(mode, "load")) whole(3);               /* the card "save" left, in another run of the program */
    else if (!strcmp(mode, "old")) { whole(3); save(4); whole(4); }
    else if (!strcmp(mode, "partial")) CHECK(count(S1 "/icon.sys") == 0 && host_size(a) == 964, "a save without its file was finished");
    else if (!strcmp(mode, "other")) CHECK(host_size(a) == 964, "another game's folder was changed");
    else return 2;
    printf("PASS %s\n", mode);
    return 0;
}
