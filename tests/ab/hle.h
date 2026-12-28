/* the little of the core that scar_ab.c and scar_speed.c use, for test_ab.c */
#ifndef TEST_HLE_H
#define TEST_HLE_H
#include <stdint.h>
#include <stdio.h>
typedef struct { int none; } R5900Ctx;
extern uint64_t hle_frame;
#define HLE_RAM_SIZE (32u << 20)
extern uint8_t hle_ram[HLE_RAM_SIZE];
void test_log(const char *f, ...);
#define LOG(...) test_log(__VA_ARGS__)
#endif
