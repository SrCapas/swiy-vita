/* win_symbols.c - Windows x64 layer: dladdr / backtrace_symbols from the program's own COFF symbol table (the .exe on
 * disk; link without -s). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "win_layer.h"

typedef struct { uint32_t rva, name; } Sym;
static Sym *syms;
static int n_syms;
static char *names;
static char exe_path[1024];
static uint32_t image_size;
extern IMAGE_DOS_HEADER __ImageBase;
#define BASE ((char *)&__ImageBase)

static int by_rva(const void *a, const void *b)
{
    uint32_t x = ((const Sym *)a)->rva, y = ((const Sym *)b)->rva;
    return x < y ? -1 : x > y;
}

int win_in_exe(const void *pc)
{
    if (!image_size) image_size = ((IMAGE_NT_HEADERS64 *)(BASE + __ImageBase.e_lfanew))->OptionalHeader.SizeOfImage;
    return (char *)pc >= BASE && (char *)pc < BASE + image_size;
}

void win_symbols_load(void)
{
    static volatile LONG state;                              /* 0 not yet, 1 being read, 2 done */
    if (state == 2) return;
    if (InterlockedCompareExchange(&state, 1, 0) != 0) { while (state != 2) Sleep(1); return; }
    GetModuleFileNameA(NULL, exe_path, sizeof exe_path - 1);
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(BASE + __ImageBase.e_lfanew);
    IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    uint32_t n = nt->FileHeader.NumberOfSymbols, off = nt->FileHeader.PointerToSymbolTable, strn = 0;
    FILE *f = n ? fopen(exe_path, "rb") : NULL;
    char *t = f ? malloc((size_t)n * 18) : NULL;             /* 18-byte records */
    if (t && _fseeki64(f, off, SEEK_SET) == 0 && fread(t, 18, n, f) == n && fread(&strn, 4, 1, f) == 1 && strn >= 4) {
        size_t cap = 2 * (size_t)strn + (size_t)n * 9 + 1, used = strn;
        names = calloc(1, cap);
        syms = malloc((size_t)n * sizeof *syms);
        if (names && syms && fread(names + 4, 1, strn - 4, f) == strn - 4) {
            for (uint32_t i = 0; i < n; i++) {
                IMAGE_SYMBOL s;
                memcpy(&s, t + (size_t)i * 18, 18);
                int sn = s.SectionNumber;
                if (sn > 0 && sn <= nt->FileHeader.NumberOfSections && (sec[sn - 1].Characteristics & IMAGE_SCN_MEM_EXECUTE) &&
                    (s.StorageClass == IMAGE_SYM_CLASS_EXTERNAL || s.StorageClass == IMAGE_SYM_CLASS_STATIC) &&
                    (ISFCN(s.Type) || (!s.N.Name.Short && s.N.Name.Long < strn && !strncmp(names + s.N.Name.Long, ".weak.", 6)))) {
                    syms[n_syms].rva = sec[sn - 1].VirtualAddress + s.Value;
                    if (s.N.Name.Short) {
                        memcpy(names + used, s.N.ShortName, 8);
                        syms[n_syms].name = (uint32_t)used;
                        used += strlen(names + used) + 1;
                    } else if (!ISFCN(s.Type)) {             /* a weak definition: ".weak.<name>.<suffix>" */
                        const char *w = names + s.N.Name.Long + 6;
                        size_t k = strcspn(w, ".");
                        memcpy(names + used, w, k);
                        syms[n_syms].name = (uint32_t)used;
                        used += k + 1;
                    } else {
                        syms[n_syms].name = s.N.Name.Long < strn ? s.N.Name.Long : 0;
                    }
                    n_syms++;
                }
                i += s.NumberOfAuxSymbols;
            }
            qsort(syms, n_syms, sizeof *syms, by_rva);
        }
    }
    free(t);
    if (f) fclose(f);
    if (!n_syms) win_complain("no symbols in %s: backtraces will show addresses only", exe_path);
    InterlockedExchange(&state, 2);
}

const char *win_symbol(const void *pc, void **start)
{
    if (!win_in_exe(pc)) return NULL;
    uint32_t r = (uint32_t)((char *)pc - BASE);
    int lo = 0, hi = n_syms;
    while (lo < hi) { int m = (lo + hi) / 2; if (syms[m].rva <= r) lo = m + 1; else hi = m; }
    if (!lo) return NULL;
    if (start) *start = BASE + syms[lo - 1].rva;
    return names + syms[lo - 1].name;
}

int dladdr(const void *a, Dl_info *di)
{
    memset(di, 0, sizeof *di);
    win_symbols_load();
    if (win_in_exe(a)) {
        di->dli_fname = exe_path;
        di->dli_fbase = BASE;
        di->dli_sname = win_symbol(a, &di->dli_saddr);
        return 1;
    }
    HMODULE m;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, a, &m)) return 0;
    static __thread char path[512];
    GetModuleFileNameA(m, path, sizeof path - 1);
    di->dli_fname = path;
    di->dli_fbase = m;
    return 1;
}

char **backtrace_symbols(void *const *fr, int n)
{
    enum { W = 200 };
    char **out = malloc((size_t)n * (sizeof(char *) + W) + 1);
    if (!out) return NULL;
    char *b = (char *)(out + n);
    for (int i = 0; i < n; i++, b += W) {
        Dl_info d;
        out[i] = b;
        if (!dladdr(fr[i], &d)) { snprintf(b, W, "?() [%p]", fr[i]); continue; }
        const char *s = strrchr(d.dli_fname, '\\');
        s = s ? s + 1 : d.dli_fname;
        if (d.dli_sname)
            snprintf(b, W, "%.60s(%.90s+0x%llx) [%p]", s, d.dli_sname, (unsigned long long)((char *)fr[i] - (char *)d.dli_saddr), fr[i]);
        else
            snprintf(b, W, "%.60s(+0x%llx) [%p]", s, (unsigned long long)((char *)fr[i] - (char *)d.dli_fbase), fr[i]);
    }
    return out;
}
