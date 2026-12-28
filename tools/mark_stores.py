#!/usr/bin/env python3
"""mark_stores.py header HEADER | gen GEN_DIR - the converted game notes which blocks of memory it writes (src/scar_beside.c).

Each side has a table with a byte for each 256 bytes (c->marks, indexed by the host's address >> 8), a bit for each line of 32. The stores that follow one another from the same register,
with no call, label or jump back between them, are noted together, by the first and the last place. The stack (r29) is not noted: each side has its own.
HEADER is hle/rt/r5900_rt.h, GEN_DIR the folder of the converted C. Running it again changes nothing."""
import glob, os, re, sys

STORE = re.compile(r'rmb_(?:u?s[bhwdq]|s[wd][lr])\(m_, ')
BASE = re.compile(r'(\(uint32_t\)(?:\(\(uint64_t\)\(int64_t\)(r\d+)\)|(r\d+))), (-?\d+), ')
EVENT = re.compile(r'(?P<store>rmb_(?P<kind>u?s[bhwdq]|s[wd][lr])\(m_, )|(?P<stop>\bL\w+:|\b(?:fn|ov\d+_fn)_\w+\(c\)|\brc_dispatch\w*|\brt_\w+|\bRC_BACKEDGE\w*|\bswitch\b)|(?P<in>\{)|(?P<out>\})|\b(?P<set>r\d+) = ')
LONE = re.compile(r'\b(rmbx?|rmx?)_(u?s[bhwdq]|s[wd][lr])(?=\((?:c, )?m_, )')        # the other ways to write: noted one by one
STACK = re.compile(r'\w+\((?:c, )?m_, \(uint32_t\)\(*(?:\(uint64_t\)\(int64_t\)r29\)|r29\b|c->r\[29\])')
SIZE = {'b': 1, 'h': 2, 'w': 4, 'd': 8, 'q': 16}
SPAN = 256


def convert(text):
    out, groups, plain = [], {}, 0        # out: pieces; a group's place in out is filled in when it is closed
    at = depth = 0
    def close(reg=None):
        for r in ([reg] if reg else list(groups)):
            g = groups.pop(r, None)
            if g:
                out[g[0]] = 'RMB_MARK(m_, %s, %d), ' % (g[1], g[2]) if g[4] else 'RMB_MARKS(m_, %s, %d, %d), ' % (g[1], g[2], g[3])
    for m in EVENT.finditer(text):
        if m['stop']:
            close(); continue
        if m['in']:
            depth += 1; continue
        if m['out']:                          # what was noted inside is not noted on every way to what follows
            depth -= 1
            for r in [r for r in groups if groups[r][5] > depth]:
                close(r)
            continue
        if m['set']:
            close(m['set']); continue
        b = BASE.match(text, m.end())
        out.append(text[at:m.start()]); at = m.start()
        if not b or m['kind'][-1] in 'lr':
            continue                          # by its own address, below
        reg = b[2] or b[3]
        if reg == 'r29':
            continue
        first = int(b[4]); last = first + SIZE[m['kind'][-1]] - 1
        g = groups.get(reg)
        if g and max(last, g[3]) - min(first, g[2]) < SPAN:
            g[4] = g[4] and (g[2], g[3]) == (first, last)
            g[2] = min(g[2], first); g[3] = max(g[3], last); continue
        close(reg)
        out.append('')
        groups[reg] = [len(out) - 1, b[1], first, last, m['kind'][0] == 's', depth]    # one aligned store never lies in two blocks
    close()
    out.append(text[at:])
    text = ''.join(out)
    def lone(m):
        nonlocal plain
        if m[1] == 'rmb' and m[2][-1] not in 'lr' and BASE.match(text, text.index('m_, ', m.end()) + 4) or STACK.match(text, m.start()):
            return m[0]
        plain += 1
        return m[0].replace('_', 'n_', 1)
    return LONE.sub(lone, text), plain


def header(path):
    s = open(path).read()
    if 'RMB_MARKS' in s:
        return
    s, n = re.subn(r'typedef struct \{ uint8_t \*ram; uint32_t mask; \} R5900Mem;', 'typedef struct { uint8_t *ram; uint32_t mask; uint8_t *marks; } R5900Mem;', s)
    assert n == 1, 'R5900Mem'
    s, n = re.subn(r'(    uint32_t vu_backedges;[^\n]*\n)', r'\1    uint8_t *marks;              /* (scarface pack) the table of written blocks of ram, less ram >> 8 */\n'
                  r'    uint32_t *backedges;         /* its side\'s count of jumps back */\n    struct RcNear *near;         /* its side\'s table of functions called by address */\n', s)
    assert n == 1, 'R5900Ctx'
    s, n = re.subn(r'(#define RC_BACKEDGE\(c\) [^\n]*|#define RC_BACKEDGE_AT\(c, a\) [^\n]*)', lambda m: m[0].replace('++hle_backedge_count', '++*(c)->backedges'), s)
    assert n == 2, 'RC_BACKEDGE'
    old = 'extern uint32_t hle_backedge_count;\n'
    assert s.count(old) == 1, 'hle_backedge_count'
    s = s.replace(old, '''/* (scarface pack, src/scar_beside.c) which side runs this: 1 on the stack of the picture's part, 2 on that of its second half's, else 0 */
extern uintptr_t hle_beside_stack, hle_beside_stack2;
#define HLE_BESIDE_STACK (1u << 20)
int hle_side(void) __attribute__((const, noinline));         /* a function never changes stacks: asked once in each */
typedef struct RcNear { uint32_t a; void (*f)(struct R5900Ctx *c); } RcNear;
extern RcNear rc_near_of[3][4096];
extern uint32_t hle_backedge_of[3];
''')
    old = 'extern uint8_t *rt_vu0_mem;\n'
    assert s.count(old) == 1, 'rt_vu0_mem'
    s = s.replace(old, 'extern uint8_t *rt_vu0_mem_of[3];\n#define rt_vu0_mem rt_vu0_mem_of[hle_side()]\n')
    s, n = re.subn(r'extern uint32_t rt_vu1_top, rt_vu1_itop, rt_vu0_itop;', 'extern uint32_t rt_vu1_top, rt_vu1_itop, rt_vu0_itop_of[3];\n#define rt_vu0_itop rt_vu0_itop_of[hle_side()]', s)
    assert n == 1, 'rt_vu0_itop'
    more = '''
/* (scarface pack, tools/mark_stores.py) the lines of 32 bytes that were written: a byte for each block of 256, a bit for each of its lines */
typedef uint16_t RmMarks __attribute__((aligned(1), may_alias));
static inline __attribute__((always_inline)) void rm_mark(uint8_t *marks, uintptr_t p) { marks[p >> 8] |= (uint8_t)(1u << (p >> 5 & 7)); }
static inline __attribute__((always_inline)) void rm_marks(uint8_t *marks, uintptr_t p, uint32_t n)      /* n bytes from p, 256 at most: a line too many where they may begin in the middle of one */
{
    *(RmMarks *)(marks + (p >> 8)) |= (uint16_t)(((1u << (n + 62) / 32) - 1) << (p >> 5 & 7));
}
#define RMB_MARK(m, b, o) rm_mark((m).marks, (uintptr_t)RMB_PTR(m, b, o))
#define RMB_MARKS(m, b, first, last) rm_marks((m).marks, (uintptr_t)RMB_PTR(m, b, first), (last) - (first) + 1)
#define RM_MARKS(m, a, first, last) rm_marks((m).marks, (uintptr_t)RM_PTR(m, (a) + (first)), (last) - (first) + 1)
'''
    size = {'b': 1, 'h': 2, 'w': 4, 'd': 8}
    for x, args, call, where in (('rmb', 'R5900Mem m, uint32_t b, int32_t o, ', 'm, b, o', 'b + (uint32_t)o'), ('rm', 'R5900Mem m, uint32_t a, ', 'm, a', 'a'),
                                 ('rmbx', 'R5900Ctx *c, R5900Mem m, uint32_t b, int32_t o, ', 'c, m, b, o', 'b + (uint32_t)o'), ('rmx', 'R5900Ctx *c, R5900Mem m, uint32_t a, ', 'c, m, a', 'a')):
        for k, t in re.findall(r'static inline void +%s_(u?s[bhwdq]|s[wd][lr])\([^)]*, (const R5900Reg128 \*s|\w+ v)\)' % x, s):
            lo, hi = (-7, 7) if k[-1] in 'lr' else (0, 0) if k[0] == 's' else (0, size[k[-1]] - 1)
            test = 'if ((uint32_t)(%s) < hle_ram_end) ' % where if x[-1] == 'x' else ''
            line = 'static inline void %sn_%s(%s%s) { %sRM_MARKS(m, %s, %d, %d); %s_%s(%s, %s); }\n' % (x, k, args, t, test, where, lo, hi, x, k, call, t[-1])
            if line not in more:
                more += line
    i = s.rindex('#endif')
    open(path, 'w').write(s[:i] + more + s[i:])


def main():
    if sys.argv[1] == 'header':
        header(sys.argv[2]); return
    files = plain = marks = 0
    for f in sorted(glob.glob(os.path.join(sys.argv[2], '*.c'))):
        with open(f, encoding='utf-8', newline='') as h:
            s = h.read()
        if 'const R5900Mem m_ = {c->ram, c->ram_mask};' not in s:
            continue
        t, n = convert(s)
        t = t.replace('const R5900Mem m_ = {c->ram, c->ram_mask};', 'const R5900Mem m_ = {c->ram, c->ram_mask, c->marks};')
        with open(f, 'w', encoding='utf-8', newline='') as h:
            h.write(t)
        files += 1; plain += n; marks += t.count('RMB_MARK')
    print('mark_stores: %d files, %d marks, %d stores one by one' % (files, marks, plain))


main()
