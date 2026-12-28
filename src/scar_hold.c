/* scar_hold.c - the combat modes of enemies ("StandStill", "DefendPillar" ..: objects of the class whose record is 0x8F9318) keep the address of their
 * table of functions (0x7F5260) in their first word, set once by the constructor 005ae7e0. In the mission outside the mansion something writes a
 * small number over it (2, 3); the game then ends when it destroys the object at the end of the scenes ("indirect jump to unknown guest address").
 * What writes it is not known yet. Here the objects are remembered; once a frame the word is put back and the log tells when it had changed.
 * Written against the interfaces of PS2RC (SandstoneDev). */
#include <string.h>
#include "hle.h"
#include "scar_hold.h"
#include "scar_beside.h"

#define FUNCTIONS 0x7F5260u
#define RECORD 0x8F9318u
#define N 128
static uint32_t mode[N], modes;
static uint32_t n_back;

void GUEST_FN(scar_mode_new)(R5900Ctx *c);
HLE_FN(scar_mode_new)
{
    const uint32_t at = c->r[4].w[0] & (HLE_RAM_SIZE - 1);
    scar_beside_settle();                                     /* (--beside: scar_hold_frame goes through the list on the picture's side) */
    GUEST_FN(scar_mode_new)(c);
    for (uint32_t k = 0; k < modes; k++) if (mode[k] == at) return;
    if (modes < N) mode[modes++] = at;
    else LOG("HOLD: more than %d combat modes: the one at %08x is not looked after\n", N, (unsigned)at);
}

void GUEST_FN(scar_mode_end)(R5900Ctx *c);
HLE_FN(scar_mode_end)
{
    const uint32_t at = c->r[4].w[0] & (HLE_RAM_SIZE - 1);
    scar_beside_settle();
    for (uint32_t k = 0; k < modes; k++) if (mode[k] == at) { mode[k] = mode[--modes]; break; }
    GUEST_FN(scar_mode_end)(c);
}

void scar_hold_frame(void)
{
    for (uint32_t k = 0; k < modes; k++) {
        const uint32_t at = mode[k], was = gw(at);
        if (was == FUNCTIONS || gw(at + 20) != RECORD) continue;      /* (registered with the engine a little after it is made) */
        const uint32_t to = FUNCTIONS;
        memcpy(hle_ram + at, &to, 4); HLE_NOTE(hle_ram + at, 4);
        if (n_back++ < 24) LOG("HOLD: blank %llu: the combat mode at %08x (%.20s) had %08x over its functions: put back\n", (unsigned long long)hle_frame,
                               (unsigned)at, (const char *)hle_ram + at + 36, (unsigned)was);
    }
}