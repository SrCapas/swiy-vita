/* scar_gyro.h - aiming by moving the console, off unless asked for: see scar_gyro.c */
#ifndef SCAR_GYRO_H
#define SCAR_GYRO_H
#include <stdint.h>
int scar_gyro_option(const char *name, const char *v);   /* --gyro 0|1, --gyro-speed N, --gyro-invert 0-3 */
void scar_gyro(uint16_t *buttons, uint8_t sticks[4]);     /* from hle_pack_pad_filter */
#endif
