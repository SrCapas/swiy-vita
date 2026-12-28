/* How long the Vita's CPU waits for memory, by the kind of block and its alignment: does a larger alignment give larger pages (fewer
 * misses of the TLB)? Writes ux0:data/scarface-logs/memoria.txt and closes. Nothing of the game is in here, and nothing is changed. */
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/io/stat.h>
#include <psp2/power.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#define SIZE (16u << 20)
int _newlib_heap_size_user = 40 << 20;
static FILE *f;
static volatile uint32_t sink;
static uint32_t rnd = 1;
static uint32_t next(uint32_t n) { rnd ^= rnd << 13; rnd ^= rnd >> 17; rnd ^= rnd << 5; return rnd % n; }

/* a ring through n places in random order: each load waits for the one before. Cycles a load at the clock given; the best of 3 */
static uint32_t at[1 << 16];
static float chase(uint8_t *m, uint32_t n, uint32_t loads, float mhz)
{
    for (uint32_t k = n - 1; k; k--) { const uint32_t j = next(k + 1), t = at[k]; at[k] = at[j]; at[j] = t; }
    for (uint32_t k = 0; k < n; k++) *(uint32_t *)(m + at[k]) = at[(k + 1) % n];
    float best = 1e9f;
    for (int r = 0; r < 3; r++) {
        uint32_t p = at[0];
        for (uint32_t k = 0; k < n; k++) p = *(volatile uint32_t *)(m + p);
        const uint64_t t0 = sceKernelGetProcessTimeWide();
        for (uint32_t k = 0; k < loads / 8; k++) {
#define ONE p = *(volatile uint32_t *)(m + p);
            ONE ONE ONE ONE ONE ONE ONE ONE
        }
        const float c = (float)(sceKernelGetProcessTimeWide() - t0) * mhz / (loads & ~7u);
        sink = p;
        if (c < best) best = c;
    }
    return best;
}
static float walk(uint8_t *m, uint32_t stride, uint32_t ahead, float mhz)      /* reads in order: do prefetchers or PLD help? */
{
    float best = 1e9f;
    for (int r = 0; r < 3; r++) {
        uint32_t s = 0, n = 0;
        const uint64_t t0 = sceKernelGetProcessTimeWide();
        for (uint32_t o = 0; o + stride + ahead < SIZE / 2; o += stride, n++) { if (ahead) __builtin_prefetch(m + o + ahead); s += *(volatile uint32_t *)(m + o); }
        const float c = (float)(sceKernelGetProcessTimeWide() - t0) * mhz / n;
        sink = s;
        if (c < best) best = c;
    }
    return best;
}
static void test(const char *name, uint8_t *m, float mhz)
{
    if (!m) { fprintf(f, "%-28s nao alocou\n", name); return; }
    static const uint32_t pages[4] = {24, 96, 512, 4096};
    fprintf(f, "%-28s %08x |", name, (unsigned)(uintptr_t)m);
    for (int i = 0; i < 4; i++) {                                     /* one line a page: few bytes, many pages: the TLB alone (4096: the cache too) */
        for (uint32_t k = 0; k < pages[i]; k++) at[k] = k * 4096 + (k * 7 % 128) * 32;
        fprintf(f, " %6.1f", chase(m, pages[i], 200000, mhz));
    }
    for (uint32_t k = 0; k < 65536; k++) at[k] = k * (SIZE / 65536) + 32 * next(8);
    fprintf(f, " | %6.1f |", chase(m, 65536, 200000, mhz));
    fprintf(f, " %5.1f %5.1f %5.1f %5.1f\n", walk(m, 32, 0, mhz), walk(m, 32, 256, mhz), walk(m, 256, 0, mhz), walk(m, 256, 1024, mhz));
    fflush(f);
}
static void block(const char *name, unsigned type, unsigned align, float mhz)
{
    SceKernelAllocMemBlockOpt o = {0};
    o.size = sizeof o; o.attr = SCE_KERNEL_ALLOC_MEMBLOCK_ATTR_HAS_ALIGNMENT; o.alignment = align;
    const SceUID id = sceKernelAllocMemBlock("medida", type, SIZE, align ? &o : NULL);
    void *m = NULL;
    if (id < 0 || sceKernelGetMemBlockBase(id, &m) < 0) { fprintf(f, "%-28s erro %08x\n", name, (unsigned)id); if (id >= 0) sceKernelFreeMemBlock(id); return; }
    test(name, m, mhz);
    sceKernelFreeMemBlock(id);
}
int main(void)
{
    scePowerSetArmClockFrequency(444);
    sceIoMkdir("ux0:data/scarface-logs", 0777);
    f = fopen("ux0:data/scarface-logs/memoria.txt", "w");
    if (!f) { sceKernelExitProcess(1); return 1; }
    sceKernelChangeThreadPriority(0, 64);
    const float mhz = (float)scePowerGetArmClockFrequency();
    fprintf(f, "CPU %d MHz, barramento %d. Ciclos por leitura.\nmemoria, endereco | 24, 96, 512, 4096 paginas, uma linha em cada | espalhado em 16 MB | em ordem: 32 bytes, com PLD; 256 bytes, com PLD\n",
            scePowerGetArmClockFrequency(), scePowerGetBusClockFrequency());
    void *h = memalign(4096, SIZE);
    test("heap (como o jogo hoje)", h, mhz);
    free(h);
    block("bloco, 4 KB", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 0, mhz);
    block("bloco, 64 KB", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 0x10000, mhz);
    block("bloco, 1 MB", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 0x100000, mhz);
    block("continuo, 1 MB", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_RW, 0x100000, mhz);
    block("video", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, 0x40000, mhz);
    fprintf(f, "FIM\n");
    fclose(f);
    sceKernelExitProcess(0);
    return 0;
}