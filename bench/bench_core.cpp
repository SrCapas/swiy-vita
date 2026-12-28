// Executa as rotinas convertidas, confere o resultado contra uma versao de referencia em C++ e mede a velocidade.
// O despacho de chamadas e o checkpoint repetem o trabalho do PS2Recomp (ps2_runtime.cpp, EeScheduler.cpp),
// menos o emulador do IOP: o jogo de verdade tera esse custo a mais.
#include "bench_core.h"
#include "bench_addrs.h"
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>
#include "ps2_runtime_macros.h"
#include "ps2_runtime.h"

#if defined(_MSC_VER)
#define NOINLINE __declspec(noinline)
#else
#define NOINLINE __attribute__((noinline))
#endif

namespace gen_normal { PS2Runtime::RecompiledFunction *table(); uint32_t tableBase(); uint32_t tableSlots(); }
namespace gen_fast { PS2Runtime::RecompiledFunction *table(); uint32_t tableBase(); uint32_t tableSlots(); }

static PS2Runtime::RecompiledFunction *g_table;
static uint32_t g_base, g_slots, g_unexpected;
static uint32_t g_history[64], g_historyNext;
static uint64_t g_cycle, g_iopCycles, g_timers[4];
static std::atomic<bool> g_pending{false}, g_stop{false};
static std::atomic<uint64_t> g_deadline{~0ull};
static uint32_t g_batched;
static std::unordered_map<uint32_t, uint32_t> g_io; // o PS2Recomp procura um registrador do GIF a cada checagem completa

#define DEF(B, T) \
    T PS2Runtime::Load##B(uint8_t *, R5900Context *, uint32_t) { ++g_unexpected; return T{}; } \
    void PS2Runtime::Store##B(uint8_t *, R5900Context *, uint32_t, T) { ++g_unexpected; }
DEF(8, uint8_t)
DEF(16, uint16_t)
DEF(32, uint32_t)
DEF(64, uint64_t)
DEF(128, __m128i)

static NOINLINE bool checkpoint(uint32_t cycles) noexcept
{
    // mesmo agrupamento de EeScheduler::checkpointDue no Vita
    g_batched += cycles;
    if (g_batched < 256u && !g_pending.load(std::memory_order_relaxed)) return false;
    cycles = g_batched;
    g_batched = 0;
    const auto gif = g_io.find(0x10003020u);
    if (gif != g_io.end()) gif->second &= ~0x1F000000u;
    g_cycle += cycles;
    for (uint64_t &t : g_timers) t += cycles;
    g_iopCycles += cycles;
    if (g_pending.load(std::memory_order_acquire) || g_stop.load(std::memory_order_acquire)) return true;
    return g_cycle >= g_deadline.load(std::memory_order_acquire);
}
bool PS2Runtime::eeCheckpointDue(uint32_t cycles) noexcept { return checkpoint(cycles); }

static bool slotOf(uint32_t a, uint32_t &slot)
{
    if ((a & 3u) || a < g_base) return false;
    slot = (a - g_base) >> 2;
    return slot < g_slots;
}
NOINLINE bool PS2Runtime::hasFunction(uint32_t a) const
{
    uint32_t s = 0;
    return slotOf(a, s) && g_table[s] != nullptr;
}
NOINLINE PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t a)
{
    g_history[g_historyNext] = a;
    g_historyNext = (g_historyNext + 1u) % 64u;
    uint32_t s = 0;
    return slotOf(a, s) ? g_table[s] : nullptr;
}
bool PS2Runtime::dispatchGuestBranch(uint8_t *rdram, R5900Context *ctx, uint32_t target, uint32_t, uint32_t fallthrough,
                                     GuestBranchKind kind, const char *)
{
    ctx->pc = target;
    const bool isCall = kind == GuestBranchKind::DirectCall || kind == GuestBranchKind::IndirectCall;
    if (checkpoint(8u)) return false;
    uint32_t slot = 0;
    if (!slotOf(target, slot) || !g_table[slot]) { ++g_unexpected; return false; }
    if (!isCall) return false;
    g_history[g_historyNext] = target;
    g_historyNext = (g_historyNext + 1u) % 64u;
    RecompiledFunction fn = g_table[slot];
    fn(rdram, ctx, this);
    if (g_stop.load(std::memory_order_relaxed) || ctx->pc == 0u) return false;
    if (ctx->pc == target) ctx->pc = fallthrough;
    return ctx->pc == fallthrough;
}

static uint8_t *g_ram;
alignas(16) static R5900Context g_ctx;
alignas(64) static uint8_t g_fakeRuntime[64]; // as funcoes acima nao leem o objeto

static constexpr uint32_t kA = 0x00800000u, kB = 0x00900000u, kTab = 0x00A00000u, kStack = 0x01F00000u, kEnd = 0x1000u;
static constexpr uint32_t kN = 4096u; // elementos por passada; cabe na cache L2 do Vita

template <class T> static T rd(uint32_t a) { T v; std::memcpy(&v, g_ram + a, sizeof(T)); return v; }
template <class T> static void wr(uint32_t a, T v) { std::memcpy(g_ram + a, &v, sizeof(T)); }

static void fill(int k)
{
    uint32_t s = 0x1234567u + k;
    for (uint32_t i = 0; i < 0x20000u; i += 4)
    {
        s = s * 1664525u + 1013904223u;
        if (k == 1) { wr<float>(kA + i, (float)((int)(s >> 20) - 2048) / 64.0f); wr<float>(kB + i, 0.0f); }
        else { wr<uint32_t>(kA + i, s); wr<uint32_t>(kB + i, ~s); }
    }
    if (k == 1) for (int i = 0; i < 12; ++i) wr<float>(kTab + 4 * i, 0.25f * (float)(i - 5));
    if (k == 4)
    {
        for (uint32_t i = 0; i < 64; ++i) wr<float>(kA + 0x400 + 4 * i, (float)(i + 1) * 0.5f);
        for (uint32_t i = 0; i < 512; ++i) wr<uint32_t>(kTab + 4 * i, kSpread[(i * 197u) & 511u]);
    }
}

static uint32_t call(uint32_t pc, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    g_ctx.pc = pc;
    SET_GPR_U32((&g_ctx), 4, a0);
    SET_GPR_U32((&g_ctx), 5, a1);
    SET_GPR_U32((&g_ctx), 6, a2);
    SET_GPR_U32((&g_ctx), 7, a3);
    SET_GPR_U32((&g_ctx), 29, kStack);
    SET_GPR_U32((&g_ctx), 31, kEnd);
    PS2Runtime *rt = reinterpret_cast<PS2Runtime *>(g_fakeRuntime);
    g_table[(pc - g_base) >> 2](g_ram, &g_ctx, rt);
    if (g_ctx.pc != kEnd) ++g_unexpected;
    return GPR_U32((&g_ctx), 2);
}

static uint32_t guest(int k)
{
    switch (k)
    {
    case 0: return call(PC_bench_int, kA, kB, kN, 0);
    case 1: call(PC_bench_float, kTab, kA, kB, kN); return 0;
    case 2: call(PC_bench_copy, kA, kB, kN, 0); return 0;
    case 3: return call(PC_bench_calls, kA, kN, 0, 0);
    default: return call(PC_bench_spread, kA, kTab, 512, 0);
    }
}
static double instructions(int k)
{
    switch (k)
    {
    case 0: return 12.0 * kN;
    case 1: return 22.0 * kN;
    case 2: return 8.0 * kN;
    case 3: return 15.0 * kN;
    default: return 78.0 * 512;
    }
}

static uint32_t reference(int k)
{
    uint32_t v = 0;
    switch (k)
    {
    case 0:
        for (uint32_t i = 0; i < kN; ++i)
        {
            const uint32_t a = rd<uint32_t>(kA + 4 * i);
            v += (a << 5) ^ (a >> 3);
            wr<uint32_t>(kB + 4 * i, rd<uint32_t>(kB + 4 * i) + v);
        }
        return v;
    case 1:
        for (uint32_t i = 0; i < kN; ++i)
            for (int r = 0; r < 3; ++r)
            {
                volatile float acc = rd<float>(kTab + 16 * r) * rd<float>(kA + 16 * i); // volatile: impede fundir mult+soma
                volatile float p = rd<float>(kTab + 16 * r + 4) * rd<float>(kA + 16 * i + 4);
                acc = acc + p;
                p = rd<float>(kTab + 16 * r + 8) * rd<float>(kA + 16 * i + 8);
                acc = acc + p;
                wr<float>(kB + 16 * i + 4 * r, acc + rd<float>(kTab + 16 * r + 12));
            }
        return 0;
    case 2: std::memcpy(g_ram + kB, g_ram + kA, 32u * kN); return 0;
    case 3:
        for (uint32_t i = 0; i < kN; ++i)
        {
            const uint32_t s = rd<uint32_t>(kA) + rd<uint32_t>(kA + 4);
            wr<uint32_t>(kA + 4, s);
            v += s;
        }
        return v;
    default:
        for (uint32_t c = 0; c < 512; ++c)
        {
            const uint32_t f = (c * 197u) & 511u;
            uint32_t r = 0;
            for (uint32_t b = 0; b < 5; ++b)
            {
                const uint32_t i = ((f * 7 + b * 3) & 63) * 8, p = 0x400 + ((f + b) & 31) * 8, o = 0x800 + ((f * 3 + b) & 63) * 4;
                const uint32_t t = rd<uint32_t>(kA + i) + f + 1;
                wr<uint32_t>(kA + i + 4, t * 5);
                volatile float m = rd<float>(kA + p) * rd<float>(kA + p + 4);
                wr<float>(kA + o, m + rd<float>(kA + p));
                r += t * 5;
            }
            v += r;
        }
        return v;
    }
}

bool benchInit()
{
    g_ram = static_cast<uint8_t *>(std::calloc(PS2_RAM_SIZE + 64u, 1));
    if (!g_ram) return false;
    for (uint32_t i = 0; i < 64; ++i) g_io[0x10003000u + 16u * i] = i;
    g_ram += 64u - (reinterpret_cast<uintptr_t>(g_ram) & 63u);
    return true;
}
uint32_t benchUnexpected() { return g_unexpected; }

void benchRun(int k, BenchRow &row)
{
    static const char *const names[kBenchCount] = {"Inteiros e memoria", "Ponto flutuante", "Copia de blocos", "Chamadas curtas", "Codigo espalhado"};
    row.name = names[k];
    fill(k);
    const uint32_t expected = reference(k);
    const std::vector<uint8_t> refA(g_ram + kA, g_ram + kA + 0x20000u), refB(g_ram + kB, g_ram + kB + 0x20000u);
    row.ok = true;
    for (int variant = 0; variant < 2; ++variant)
    {
        g_table = variant ? gen_fast::table() : gen_normal::table();
        g_base = variant ? gen_fast::tableBase() : gen_normal::tableBase();
        g_slots = variant ? gen_fast::tableSlots() : gen_normal::tableSlots();
        fill(k);
        const uint32_t got = guest(k);
        row.ok = row.ok && got == expected && std::memcmp(refA.data(), g_ram + kA, refA.size()) == 0 &&
                 std::memcmp(refB.data(), g_ram + kB, refB.size()) == 0;
        double best = 0;
        for (int round = 0; round < 3; ++round) // melhor de tres medicoes de 0,25 s
        {
            uint64_t n = 0;
            const uint64_t start = benchMicros();
            uint64_t now = start;
            do
            {
                for (int i = 0; i < 4; ++i) guest(k);
                n += 4;
                now = benchMicros();
            } while (now - start < 250000u);
            const double mips = instructions(k) * (double)n / (double)(now - start);
            if (mips > best) best = mips;
        }
        (variant ? row.mipsFast : row.mipsNormal) = best;
    }
}
