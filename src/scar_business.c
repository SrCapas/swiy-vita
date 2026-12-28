/* scar_business.c - the big blue map opened by BUSINESS on the satellite phone could not be left: no button closed it.
 *
 * The panel over that map (EHE_BUSINESS_DETAIL_HUD) is the one that reads the buttons. It needs two files: a code overlay (group 2) and
 * businessdetail.p3d. When the .p3d arrives, 00467820 asks whether the overlay is ready; if not, it sets bit 0x40 of the part's flags and the
 * part's update (004689d0) asks again on every frame. But this part has an update of its own, 005e7ff0, which returns at once while the part is
 * not on the screen, so nobody ever asked again. On the console the disc is slow and the overlay is always ready by then; here both files arrive
 * in the same frame, the overlay's constructors run at the end of that frame, and the panel stayed waiting with the map open for good.
 * It is the only part of the screen with an overlay whose update leaves the wait out. Here it asks again as the others do.
 *
 * hooks.def: HOOK(005e7ff0, scar_business_update)
 * Written against the interfaces of PS2RC (SandstoneDev). */
#include "hle.h"

#define PART_FLAGS 0x64u                                              /* 1: on the screen, 0x20: loading, 0x40: waits for its overlay */
#define WAITS_FOR_OVERLAY 0x40u
#define PART_LOADED 0x00467820u                                       /* (part): shows it, or sets the wait again */

void GUEST_FN(scar_business_update)(R5900Ctx *c);
HLE_FN(scar_business_update)
{
    const uint32_t part = c->r[4].w[0] & (HLE_RAM_SIZE - 1);
    if (hle_ram[part + PART_FLAGS] & WAITS_FOR_OVERLAY) {
        const uint64_t a0 = c->r[4].d[0], a1 = c->r[5].d[0], ra = c->r[31].d[0];
        rc_dispatch(c, PART_LOADED);
        c->r[4].d[0] = a0;
        c->r[5].d[0] = a1;
        c->r[31].d[0] = ra;
        if (!(hle_ram[part + PART_FLAGS] & WAITS_FOR_OVERLAY)) LOG("BUSINESS: the panel's overlay came after its file: opened at blank %llu\n", (unsigned long long)hle_frame);
    }
    GUEST_FN(scar_business_update)(c);
}
