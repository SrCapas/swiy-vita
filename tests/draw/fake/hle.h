/* just enough of PS2RC's hle.h for the tests in this folder: memory of our own, nothing of the game */
#ifndef HLE_H
#define HLE_H
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define HLE_RAM_SIZE (32u << 20)
extern uint8_t hle_ram[HLE_RAM_SIZE], hle_spr[0x4000];
extern uint64_t hle_frame;
#define LOG(...) printf(__VA_ARGS__)
#define VITA_DATA_DIR "."
#define HLE_NOTE(p, n) ((void)0)             /* what is written to the game's memory: only told with SCAR_BESIDE */
static inline uint32_t gw(uint32_t a) { uint32_t v; memcpy(&v, hle_ram + (a & (HLE_RAM_SIZE - 1) & ~3u), 4); return v; }
void hle_die(const char *f, ...);
double hle_host_seconds(void);
#endif
