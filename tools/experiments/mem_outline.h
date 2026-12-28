// Experimento de tamanho: tira o caminho raro dos acessos a memoria de dentro de cada funcao gerada.
// Mesma semantica das macros originais: endereco especial -> runtime; quebra no fim da RAM -> copia byte a byte.
// MEM_MODE 1 = so o caminho raro vira chamada | MEM_MODE 2 = o acesso inteiro vira chamada
#pragma once
#include <stdexcept>
#include "ps2_runtime_macros.h"
#include "ps2_runtime.h"

#define X_ARGS uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t a
#define X_DEF(BITS, T)                                                              \
    __declspec(noinline) inline T xSlowRead##BITS(X_ARGS)                           \
    {                                                                               \
        return PS2Runtime::isSpecialAddress(a) ? (T)runtime->Load##BITS(rdram, ctx, a) \
                                               : Ps2FastRead##BITS(rdram, a);       \
    }                                                                               \
    __declspec(noinline) inline void xSlowWrite##BITS(X_ARGS, T v)                  \
    {                                                                               \
        if (PS2Runtime::isSpecialAddress(a))                                        \
            runtime->Store##BITS(rdram, ctx, a, v);                                 \
        else                                                                        \
            Ps2FastWrite##BITS(rdram, a, v);                                        \
    }                                                                               \
    __forceinline T xRead##BITS(X_ARGS)                                             \
    {                                                                               \
        const uint32_t o = a & PS2_RAM_MASK;                                        \
        if (PS2Runtime::isSpecialAddress(a) || o > PS2_RAM_SIZE - sizeof(T))        \
            return xSlowRead##BITS(rdram, ctx, runtime, a);                         \
        T v;                                                                        \
        std::memcpy(&v, rdram + (sizeof(T) == 16 ? (o & ~0xFu) : o), sizeof(T));    \
        return v;                                                                   \
    }                                                                               \
    __forceinline void xWrite##BITS(X_ARGS, T v)                                    \
    {                                                                               \
        const uint32_t o = a & PS2_RAM_MASK;                                        \
        if (PS2Runtime::isSpecialAddress(a) || o > PS2_RAM_SIZE - sizeof(T))        \
        {                                                                           \
            xSlowWrite##BITS(rdram, ctx, runtime, a, v);                            \
            return;                                                                 \
        }                                                                           \
        std::memcpy(rdram + (sizeof(T) == 16 ? (o & ~0xFu) : o), &v, sizeof(T));    \
    }
X_DEF(8, uint8_t)
X_DEF(16, uint16_t)
X_DEF(32, uint32_t)
X_DEF(64, uint64_t)
X_DEF(128, __m128i)

#undef READ8
#undef READ16
#undef READ32
#undef READ64
#undef READ128
#undef WRITE8
#undef WRITE16
#undef WRITE32
#undef WRITE64
#undef WRITE128
#if MEM_MODE == 2
#define X_R(B) xSlowRead##B
#define X_W(B) xSlowWrite##B
#else
#define X_R(B) xRead##B
#define X_W(B) xWrite##B
#endif
#define READ8(addr) X_R(8)(rdram, ctx, runtime, (uint32_t)(addr))
#define READ16(addr) X_R(16)(rdram, ctx, runtime, (uint32_t)(addr))
#define READ32(addr) X_R(32)(rdram, ctx, runtime, (uint32_t)(addr))
#define READ64(addr) X_R(64)(rdram, ctx, runtime, (uint32_t)(addr))
#define READ128(addr) X_R(128)(rdram, ctx, runtime, (uint32_t)(addr))
#define WRITE8(addr, val) X_W(8)(rdram, ctx, runtime, (uint32_t)(addr), (uint8_t)(val))
#define WRITE16(addr, val) X_W(16)(rdram, ctx, runtime, (uint32_t)(addr), (uint16_t)(val))
#define WRITE32(addr, val) X_W(32)(rdram, ctx, runtime, (uint32_t)(addr), (uint32_t)(val))
#define WRITE64(addr, val) X_W(64)(rdram, ctx, runtime, (uint32_t)(addr), (uint64_t)(val))
#define WRITE128(addr, val) X_W(128)(rdram, ctx, runtime, (uint32_t)(addr), (val))
