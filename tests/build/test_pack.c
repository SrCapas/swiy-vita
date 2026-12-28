/* test_pack.c - module of the test copy of the example pack (Test-Build.ps1): options that make the program misbehave, so
 * the limits of Try-Ps2rc.ps1 and the crash reports are checked in the real harness. */
#include <stdio.h>
#include <string.h>
#include "hle.h"
#include "test_pack.h"

static const char *what = "";
int hle_pack_host_arg(int argc, char **argv, int *i)
{
    if (strcmp(argv[*i], "--test") || *i + 1 >= argc) return 0;
    what = argv[++*i];
    return 1;
}
__attribute__((noinline)) static void test_null_write(void) { *(volatile int *)(uintptr_t)0x40 = 1; }
__attribute__((noinline)) static int test_recursion(int n) { volatile char b[900]; b[n % 900] = 1; return test_recursion(n + 1) + b[n % 899]; }
/* called on the guest thread's coroutine at every main-loop iteration */
void hle_pack_frame_tick(void)
{
    static int n;
    if (++n != 30) return;
    LOG("test pack: value %d, size %zu, 64-bit %llx, option '%s'\n", TEST_VALUE, sizeof(R5900Ctx), 0x123456789abcdefull, what);
    if (!strcmp(what, "crash")) test_null_write();
    if (!strcmp(what, "overflow")) test_recursion(0);
    if (!strcmp(what, "stuck")) for (;;) { __asm__ volatile("" ::: "memory"); }
    if (!strcmp(what, "spam")) for (;;) LOG("spam spam spam spam spam spam spam spam spam spam spam spam\n");
}
