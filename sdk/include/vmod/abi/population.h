#ifndef VMOD_ABI_POPULATION_H
#define VMOD_ABI_POPULATION_H

#include <stdint.h>

#define VMOD_POPULATION_LEVEL_COUNT 60u

typedef struct vmod_population {
    uint16_t levels[VMOD_POPULATION_LEVEL_COUNT];
} vmod_population;

#endif