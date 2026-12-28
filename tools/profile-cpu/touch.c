/* which lines of code each side runs in a frame, how often and in what order: for each side and 8 bytes of code (tools/make_ahead.py): frames, sum of the place (0..1) of its first run */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <qemu-plugin.h>
QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;
#define N (0x1000000u / 8)
static uint32_t *st[4], *cn[4]; static float *pl[4]; static uint32_t *ls[4]; static uint32_t nl[4], fr = 1; static uint64_t mark, from, to, seen; static int on; static const char *out;
static void ins(unsigned v, void *u) { if (!on) return; v = v > 3 ? 3 : v; uint32_t l = (uint32_t)(uintptr_t)u >> 3; if (l >= N || st[v][l] == fr) return; st[v][l] = fr; ls[v][nl[v]++] = l; }
static void hit(unsigned c, void *u) { (void)c; (void)u; seen++; if (on) for (int k = 0; k < 4; k++) { for (uint32_t i = 0; i < nl[k]; i++) { cn[k][ls[k][i]]++; pl[k][ls[k][i]] += (float)i / nl[k]; } nl[k] = 0; } fr++; if (seen == from) on = 1; if (seen == to) { FILE *f = fopen(out, "wb"); for (int k = 0; k < 4; k++) { fwrite(cn[k], 4, N, f); fwrite(pl[k], 4, N, f); } fclose(f); exit(0); } }
static void tb(qemu_plugin_id_t id, struct qemu_plugin_tb *t) { (void)id; size_t n = qemu_plugin_tb_n_insns(t); uint32_t last = ~0u; for (size_t i = 0; i < n; i++) { struct qemu_plugin_insn *x = qemu_plugin_tb_get_insn(t, i); uint32_t a = qemu_plugin_insn_vaddr(x); if (a >> 3 != last) { last = a >> 3; qemu_plugin_register_vcpu_insn_exec_cb(x, ins, QEMU_PLUGIN_CB_NO_REGS, (void *)(uintptr_t)a); } if (a == mark) qemu_plugin_register_vcpu_insn_exec_cb(x, hit, QEMU_PLUGIN_CB_NO_REGS, NULL); } }
QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info, int argc, char **argv) { (void)info; for (int k = 0; k < 4; k++) st[k] = calloc(N, 4), cn[k] = calloc(N, 4), pl[k] = calloc(N, 4), ls[k] = calloc(N, 4); for (int i = 0; i < argc; i++) { char *v = strchr(argv[i], '=') + 1; if (!strncmp(argv[i], "mark", 4)) mark = strtoull(v, 0, 16); else if (!strncmp(argv[i], "from", 4)) from = strtoull(v, 0, 10); else if (!strncmp(argv[i], "to", 2)) to = strtoull(v, 0, 10); else out = strdup(v); } qemu_plugin_register_vcpu_tb_trans_cb(id, tb); return 0; }
