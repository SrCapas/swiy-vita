/* scar_pool.c - see scar_pool.h */
#include <string.h>
#include "scar_pool.h"

#define N(a) (sizeof(a) / sizeof *(a))
static uint32_t whole(size_t n) { return (uint32_t)((n + 63) & ~(size_t)63); }

void scar_pool_start(ScarPool *p, size_t cap)
{
    const uint32_t low = p->cap ? p->low : (uint32_t)cap;
    p->cap = p->left = (uint32_t)cap;
    p->low = low;
    p->spans = 1;
    p->late_in = p->late_out = 0;
    p->span[0] = (ScarSpan){0, (uint32_t)cap};
}

/* the smallest stretch that holds it: big ones stay whole for big textures */
size_t scar_pool_take(ScarPool *p, size_t bytes)
{
    const uint32_t n = whole(bytes ? bytes : 1);
    uint32_t best = p->spans;
    if (bytes > p->cap) return SCAR_POOL_NONE;
    for (uint32_t k = 0; k < p->spans; k++)
        if (p->span[k].n >= n && (best == p->spans || p->span[k].n < p->span[best].n)) { best = k; if (p->span[k].n == n) break; }
    if (best == p->spans) return SCAR_POOL_NONE;
    const uint32_t at = p->span[best].at;
    p->span[best].at += n;
    p->span[best].n -= n;
    if (!p->span[best].n) { p->spans--; memmove(p->span + best, p->span + best + 1, (p->spans - best) * sizeof *p->span); }
    p->left -= n;
    if (p->left < p->low) p->low = p->left;
    return at;
}

static int back(ScarPool *p, uint32_t at, uint32_t n)
{
    uint32_t a = 0, b = p->spans;
    while (a < b) { const uint32_t m = (a + b) / 2; if (p->span[m].at < at) a = m + 1; else b = m; }
    const int before = a > 0 && p->span[a - 1].at + p->span[a - 1].n == at, after = a < p->spans && at + n == p->span[a].at;
    if (before && after) {
        p->span[a - 1].n += n + p->span[a].n;
        p->spans--;
        memmove(p->span + a, p->span + a + 1, (p->spans - a) * sizeof *p->span);
    } else if (before) p->span[a - 1].n += n;
    else if (after) { p->span[a].at = at; p->span[a].n += n; }
    else {
        if (p->spans == N(p->span)) return 0;
        memmove(p->span + a + 1, p->span + a, (p->spans - a) * sizeof *p->span);
        p->span[a] = (ScarSpan){at, n};
        p->spans++;
    }
    p->left += n;
    return 1;
}

int scar_pool_give(ScarPool *p, size_t at, size_t bytes, uint32_t frame)
{
    if (p->late_in - p->late_out == N(p->late)) return 0;
    p->late[p->late_in++ % N(p->late)] = (ScarLate){(uint32_t)at, whole(bytes ? bytes : 1), frame};
    return 1;
}

void scar_pool_frame(ScarPool *p, uint32_t frame)
{
    while (p->late_out != p->late_in) {
        const ScarLate *l = &p->late[p->late_out % N(p->late)];
        if (frame - l->frame < SCAR_POOL_WAIT) return;
        back(p, l->at, l->n);
        p->late_out++;
    }
}
