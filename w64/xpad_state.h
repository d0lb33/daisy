#pragma once
#include <stdint.h>

typedef struct { uint16_t b; uint8_t lt, rt; int16_t lx, ly, rx, ry; } __attribute__((packed)) xpad;
