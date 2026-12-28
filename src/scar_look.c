/* scar_look.c - the PS Vita and its buttons where the game shows a DualShock 2: pictures of the tutorial, the button signs inside the texts (letters of
 * the game's font) and the buttons' names. The new ones are laid over what is read from the disc; the disc image stays as it is.
 * scar_look_data.h is made by tools/make_vita_look.py. `--vita-look 0`: the DualShock 2, as on the PS2. */
#include <stdlib.h>
#include <string.h>
#include "hle.h"
#include "scar_look.h"
#include "scar_look_data.h"

static int on = 1;

int scar_look_option(const char *name, const char *v)
{
    if (strcmp(name, "--vita-look")) return 0;
    on = atoi(v);
    return 1;
}

void hle_pack_disc_read(uint32_t lsn, uint32_t n, uint8_t *to)        /* the core has read n sectors from lsn on (core-edits/look.json); any thread */
{
    if (!on || lsn > look[sizeof look / sizeof look[0] - 1].sector + 5 || lsn + n <= look[0].sector) return;
    const uint8_t *b = look_bytes;
    const int64_t from = (int64_t)lsn * 2048, till = from + (int64_t)n * 2048;
    for (size_t k = 0; k < sizeof look / sizeof look[0]; b += look[k++].n) {
        const int64_t at = (int64_t)look[k].sector * 2048 + look[k].at, end = at + look[k].n;
        const int64_t a = at > from ? at : from, z = end < till ? end : till;
        if (a < z) memcpy(to + (a - from), b + (a - at), (size_t)(z - a));
    }
}