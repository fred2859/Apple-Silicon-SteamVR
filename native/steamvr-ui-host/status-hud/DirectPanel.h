#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t display;
    int32_t mode;
    double rate;
    uint32_t mask;
} DirectState;
DirectState directRead(void);
int directApply(DirectState expected, int hz);
#ifdef __cplusplus
}
#endif
