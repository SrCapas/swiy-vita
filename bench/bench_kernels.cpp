// Inclui o codigo gerado a partir de build\bench\bench.elf dentro de um namespace, para poder
// compilar a mesma rotina com opcoes diferentes (GEN_NS=gen_normal / gen_fast) no mesmo programa.
#include <stdexcept>
#include <cstdint>
#if defined(PS2X_FAST_FLOAT) // nomes proprios: duas definicoes da mesma funcao inline seriam erro
#define ps2_fnormal ps2_fnormal_fast
#define ps2_fadd ps2_fadd_fast
#define ps2_fsub ps2_fsub_fast
#define ps2_fmul ps2_fmul_fast
#endif
#include "ps2_runtime_macros.h"
#include "ps2_runtime.h"
#include "ps2_syscalls.h"
#include "ps2_stubs.h"

namespace GEN_NS
{
#include "bench_all.inc"
PS2Runtime::RecompiledFunction *table() { return g_ps2RecompiledFunctionTable; }
uint32_t tableBase() { return g_ps2RecompiledFunctionTableBase; }
uint32_t tableSlots() { return g_ps2RecompiledFunctionTableSlotCount; }
}
