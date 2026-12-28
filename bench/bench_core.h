#pragma once
#include <cstdint>
#include <string>

struct BenchRow
{
    const char *name;
    double mipsNormal = 0;  // milhoes de instrucoes de PS2 por segundo, ponto flutuante com conferencia
    double mipsFast = 0; // idem, sem a conferencia (experimental)
    bool ok = false;      // resultado igual ao da versao de referencia
};

constexpr int kBenchCount = 5;
uint64_t benchMicros(); // fornecido por cada plataforma
bool benchInit();
void benchRun(int index, BenchRow &row);
uint32_t benchUnexpected(); // chamadas ao caminho raro de memoria ou a funcao inexistente (deve ser 0)
