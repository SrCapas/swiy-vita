#include "bench_core.h"
#include <chrono>
#include <cstdio>

uint64_t benchMicros()
{
    using namespace std::chrono;
    return (uint64_t)duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

int main()
{
    if (!benchInit()) return 2;
    bool ok = true;
    for (int k = 0; k < kBenchCount; ++k)
    {
        BenchRow r;
        benchRun(k, r);
        ok = ok && r.ok;
        std::printf("%-20s normal %7.1f  flut.rapido %7.1f  %s\n", r.name, r.mipsNormal, r.mipsFast, r.ok ? "certo" : "ERRADO");
    }
    std::printf("inesperados: %u\n", benchUnexpected());
    return ok && benchUnexpected() == 0 ? 0 : 1;
}
