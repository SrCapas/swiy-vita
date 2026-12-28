#include <stdint.h>
typedef struct { struct { float x, y, z; } angularVelocity; } SceMotionState;
int sceMotionStartSampling(void), sceMotionStopSampling(void), sceMotionGetState(SceMotionState *s);
