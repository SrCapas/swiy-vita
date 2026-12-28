/* scar_member.c - the compiler's helper for calls through a pointer to a member function (006e97d0; t9: the pointer; 206 places call it).
 * It takes its input in t9, which is outside the calling convention, so the converter translates it "exact": who calls it reads every register back
 * from the context afterwards. But it leaves with a jump to the member function, and that one is translated by the convention: it keeps s0-s7, fp and
 * f20-f31 in variables of its own and may leave other values in their places in the context. The converter keeps them only around calls of exact
 * functions (rt_cs_save), not around this jump. So the caller went on with a stranger's s0: 0060d800 then wrote the number a script's function gave
 * back over the first word of an object made meanwhile (the "combat modes" of scar_hold.c; the game ended when it destroyed them).
 * Here they are kept around the jump. Written against the interfaces of PS2RC (SandstoneDev). */
#include <string.h>
#include "hle.h"

void GUEST_FN(scar_member_call)(R5900Ctx *c);
HLE_FN(scar_member_call)
{
    R5900CSave kept;
    rt_cs_save(c, &kept);
#ifndef __vita__
    const uint32_t from = c->r[31].w[0];
#endif
    GUEST_FN(scar_member_call)(c);
#ifndef __vita__                                                      /* on the PC the log tells where it would have gone wrong */
    static uint32_t seen[64], n;
    static const uint8_t reg[9] = {16, 17, 18, 19, 20, 21, 22, 23, 30};
    for (int k = 0; k < 9; k++) if (c->r[reg[k]].d[0] != kept.r[k].d[0]) {
        uint32_t i = 0;
        while (i < n && seen[i] != from) i++;
        if (i == n && n < 64) {
            seen[n++] = from;
            LOG("MEMBER: blank %llu: the call before %08x came back with r%d = %08x in place of %08x: kept\n", (unsigned long long)hle_frame,
                (unsigned)from, reg[k], (unsigned)c->r[reg[k]].w[0], (unsigned)kept.r[k].w[0]);
        }
        break;
    }
#endif
    rt_cs_restore(c, &kept);
}
