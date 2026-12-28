/* scar_rmv.h - the pictures of the game's movies (.rmv): see scar_rmv.c */
#ifndef SCAR_RMV_H
#define SCAR_RMV_H
#include <stddef.h>
#include <stdint.h>

/* one picture of w x h (multiples of 16) from n bytes at p, as 32-bit pixels (R, G, B, A = 0x80 in memory order) into out, `stride` pixels a line.
   SCAR_RMV_BEHIND bytes behind the n are read too when the data make no sense: they must be there.
   Returns the bytes used up to the end of the picture's end code, or 0 when the data are not a picture this knows. */
size_t scar_rmv_picture(const uint8_t *p, size_t n, int w, int h, uint32_t *out, int stride);
/* where the first picture's end code ends in n bytes at p; 0 = it is not there. No picture holds that code inside */
size_t scar_rmv_end(const uint8_t *p, size_t n);
#define SCAR_RMV_BEHIND 2048
#endif
