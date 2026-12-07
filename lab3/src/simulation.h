#ifndef SIMULATION_H
#define SIMULATION_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint64_t rounds;
    uint64_t score1;
    uint64_t score2;
    uint64_t experiments;
    uint64_t seed;
    size_t threads;
    int verbose;
} Config;

typedef struct {
    uint64_t wins1;
    uint64_t wins2;
    uint64_t draws;
} Result;

int simulate(const Config *config, Result *result);

#endif
