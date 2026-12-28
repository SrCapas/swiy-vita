// Tela e controle do teste no Vita. Grava o resultado em ux0:data/ps2bench/resultado.txt.
#include "bench_core.h"
#include "font.h" // gerado por Build-Bench.ps1: kFont[95][24], 12 pontos por linha
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <psp2/ctrl.h>
#include <psp2/display.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>

unsigned int _newlib_heap_size_user = 64 * 1024 * 1024;

uint64_t benchMicros() { return sceKernelGetProcessTimeWide(); }

static uint32_t *g_fb;
static int g_line;
static std::string g_log;

static void print(uint32_t color, const char *fmt, ...)
{
    char text[96];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    g_log += text;
    g_log += "\n";
    const int y0 = 12 + g_line++ * 25;
    if (y0 + 24 > 544) return;
    for (int c = 0; text[c] && c < 78; ++c)
    {
        const unsigned ch = (unsigned char)text[c];
        if (ch < 32 || ch > 126) continue;
        for (int y = 0; y < 24; ++y)
            for (int x = 0; x < 12; ++x)
                if (kFont[ch - 32][y] & (0x800 >> x)) g_fb[(y0 + y) * 960 + 12 + c * 12 + x] = color;
    }
}

static bool initScreen()
{
    const SceUID block = sceKernelAllocMemBlock("fb", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, 2 * 1024 * 1024, nullptr);
    if (block < 0 || sceKernelGetMemBlockBase(block, reinterpret_cast<void **>(&g_fb)) < 0) return false;
    std::memset(g_fb, 0, 2 * 1024 * 1024);
    SceDisplayFrameBuf fb{};
    fb.size = sizeof(fb);
    fb.base = g_fb;
    fb.pitch = 960;
    fb.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
    fb.width = 960;
    fb.height = 544;
    return sceDisplaySetFrameBuf(&fb, SCE_DISPLAY_SETBUF_NEXTFRAME) >= 0;
}

int main()
{
    if (!initScreen()) sceKernelExitProcess(1);
    constexpr uint32_t white = 0xFFFFFFFF, green = 0xFF60FF60, red = 0xFF6060FF, yellow = 0xFF60FFFF, gray = 0xFFB0B0B0;
    print(yellow, "TESTE DE VELOCIDADE v4 (sem jogo)");
    print(gray, "Milhoes de instrucoes de PS2 por segundo. Leva uns 20 segundos.");
    if (!benchInit())
    {
        print(red, "ERRO: sem memoria");
    }
    else
    {
        const int clocks[2] = {333, 444};
        for (int clock : clocks)
        {
            const int rc = scePowerSetArmClockFrequency(clock);
            sceKernelDelayThread(100 * 1000);
            print(yellow, "Pedido %d MHz, em uso %d MHz%s", clock, scePowerGetArmClockFrequency(), rc < 0 ? " (pedido recusado)" : "");
            print(gray, "%-20s %10s %12s", "", "normal", "flut.rapido");
            for (int k = 0; k < kBenchCount; ++k)
            {
                BenchRow r;
                benchRun(k, r);
                print(r.ok ? white : red, "%-20s %10.1f %12.1f  %s", r.name, r.mipsNormal, r.mipsFast, r.ok ? "certo" : "ERRADO");
                sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
            }
        }
        const bool clean = benchUnexpected() == 0;
        print(clean ? green : red, clean ? "FIM. Tire uma foto desta tela." : "FIM, com %u eventos inesperados.", benchUnexpected());
    }
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir("ux0:data/ps2bench", 0777);
    const SceUID f = sceIoOpen("ux0:data/ps2bench/resultado.txt", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
    if (f >= 0)
    {
        sceIoWrite(f, g_log.data(), g_log.size());
        sceIoClose(f);
    }
    print(gray, "START para sair.");
    for (;;)
    {
        SceCtrlData pad{};
        sceCtrlPeekBufferPositive(0, &pad, 1);
        if (pad.buttons & SCE_CTRL_START) break;
        sceKernelDelayThread(50 * 1000);
    }
    sceKernelExitProcess(0);
    return 0;
}
