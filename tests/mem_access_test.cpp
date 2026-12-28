// Compara as macros READ*/WRITE* compactas com o comportamento original do PS2Recomp:
//   endereco especial -> PS2Runtime::Load/Store; demais -> Ps2FastRead/Ps2FastWrite (com volta no fim da RAM).
// Load/Store sao definidos aqui para registrar a chamada; nao se usa o runtime de verdade.
#include <cstdio>
#include <stdexcept>
#include <vector>
#include "ps2_runtime_macros.h"
#include "ps2_runtime.h"

struct Call { int bits = 0; bool store = false; uint32_t addr = 0; uint64_t lo = 0, hi = 0; int count = 0; };
static Call g_call;
static void record(int bits, bool store, uint32_t a, uint64_t lo = 0, uint64_t hi = 0)
{
    const int n = g_call.count + 1;
    g_call = {bits, store, a, lo, hi, n};
}
#define DEF(B, T) \
    T PS2Runtime::Load##B(uint8_t *, R5900Context *, uint32_t a) { record(B, false, a); return (T)(0x1122334455667788ull ^ a); } \
    void PS2Runtime::Store##B(uint8_t *, R5900Context *, uint32_t a, T v) { record(B, true, a, (uint64_t)v); }
DEF(8, uint8_t)
DEF(16, uint16_t)
DEF(32, uint32_t)
DEF(64, uint64_t)
__m128i PS2Runtime::Load128(uint8_t *, R5900Context *, uint32_t a) { record(128, false, a); return _mm_set_epi64x(a, ~(int64_t)a); }
void PS2Runtime::Store128(uint8_t *, R5900Context *, uint32_t a, __m128i v)
{
    uint64_t q[2];
    std::memcpy(q, &v, 16);
    record(128, true, a, q[0], q[1]);
}

static int g_fail = 0;
static long g_checks = 0;
static void check(bool ok, const char *what, uint32_t a)
{
    ++g_checks;
    if (!ok && ++g_fail <= 20) std::printf("FALHOU %s em 0x%08X\n", what, a);
}
template <class T> static bool same(const T &a, const T &b) { return std::memcmp(&a, &b, sizeof(T)) == 0; }

int main()
{
    std::vector<uint8_t> ram(PS2_RAM_SIZE), ref;
    uint32_t seed = 12345;
    for (auto &b : ram) { seed = seed * 1664525u + 1013904223u; b = (uint8_t)(seed >> 24); }
    ref = ram;
    uint8_t *rdram = ram.data();
    R5900Context *ctx = nullptr;
    PS2Runtime *runtime = nullptr; // Load/Store acima nao usam o objeto

    std::vector<uint32_t> addrs;
    const uint32_t bases[] = {0u, 0x00100000u, 0x01FFFFE0u, 0x02000000u, 0x20000000u, 0x21FFFFE0u, 0x30100000u, 0x10000000u, 0x1000F000u,
                              0x11000000u, 0x12000000u, 0x1FC00000u, 0x70000000u, 0x70003FE0u, 0x80000000u, 0x81FFFFE0u, 0xA0000000u, 0xFFFFFFE0u};
    for (uint32_t b : bases) for (uint32_t i = 0; i < 40; ++i) addrs.push_back(b + i);
    for (int i = 0; i < 200000; ++i) { seed = seed * 1664525u + 1013904223u; addrs.push_back(seed); }

    long special = 0, wrapped = 0;
    for (uint32_t a : addrs)
    {
        const bool sp = PS2Runtime::isSpecialAddress(a);
        special += sp;
        wrapped += !sp && (a & PS2_RAM_MASK) > PS2_RAM_SIZE - 16;
        uint64_t q[2] = {0xA1B2C3D4E5F60718ull ^ a, 0x0F1E2D3C4B5A6978ull + a};
        __m128i v128;
        std::memcpy(&v128, q, 16);
#define ONE(B, T, V)                                                                                         \
        {                                                                                                    \
            const T v = (V);                                                                                 \
            g_call = {};                                                                                     \
            const T got = READ##B(a);                                                                        \
            const Call c = g_call;                                                                           \
            if (sp) { const T e = runtime->Load##B(rdram, ctx, a);                                           \
                check(same(got, e) && c.count == 1 && c.bits == B && !c.store && c.addr == a, "READ" #B, a); } \
            else check(c.count == 0 && same(got, Ps2FastRead##B(ref.data(), a)), "READ" #B, a);              \
            g_call = {};                                                                                     \
            WRITE##B(a, v);                                                                                  \
            uint64_t w[2] = {0, 0};                                                                          \
            std::memcpy(w, &v, sizeof(T));                                                                   \
            if (sp) check(g_call.count == 1 && g_call.bits == B && g_call.store && g_call.addr == a &&       \
                          g_call.lo == w[0] && g_call.hi == w[1], "WRITE" #B, a);                            \
            else { Ps2FastWrite##B(ref.data(), a, v); bool ok = g_call.count == 0;                           \
                for (uint32_t k = 0; k < 48; ++k) { const uint32_t o = ((a & PS2_RAM_MASK) + k - 16u) & PS2_RAM_MASK; ok &= ram[o] == ref[o]; } \
                check(ok, "WRITE" #B, a); }                                                                  \
        }
        ONE(8, uint8_t, (uint8_t)q[0])
        ONE(16, uint16_t, (uint16_t)q[0])
        ONE(32, uint32_t, (uint32_t)q[0])
        ONE(64, uint64_t, q[0])
        ONE(128, __m128i, v128)
    }
    check(ram == ref, "RAM inteira", 0);
    // o endereco e o valor devem ser avaliados uma unica vez
    int ea = 0, ev = 0;
    WRITE32((++ea, 0x100u), (++ev, 7u));
    check(ea == 1 && ev == 1, "avaliacao unica", 0x100u);
    std::printf("enderecos=%zu especiais=%ld fim-da-RAM=%ld verificacoes=%ld falhas=%d\n", addrs.size(), special, wrapped, g_checks, g_fail);
    return g_fail != 0 || special == 0 || wrapped == 0;
}
