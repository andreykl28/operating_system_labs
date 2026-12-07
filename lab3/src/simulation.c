#define _GNU_SOURCE
#include "simulation.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <inttypes.h>

typedef struct {
    const Config *config;
    uint64_t begin;
    uint64_t end;
    Result result;
} Task;

/* SplitMix64 by Sebastiano Vigna (public domain). */
static uint64_t next_random(uint64_t *state)
{
    uint64_t z = (*state += UINT64_C(0x9e3779b97f4a7c15));
    z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
    return z ^ (z >> 31);
}

static uint64_t dice_value(uint64_t *state)
{
    uint64_t x;
    do {
        x = next_random(state);
    } while (x < UINT64_C(4));
    return x % 6 + 1;
}

static void *run_task(void *argument)
{
    Task *task = argument;
    const Config *c = task->config;
    Result local = {0, 0, 0};
    if (c->verbose) {
        long tid = syscall(SYS_gettid);
        if (tid == -1) {
            perror("gettid");
            exit(EXIT_FAILURE);
        }
        fprintf(stderr, "PID=%ld TID=%ld experiments=[%" PRIu64 ",%" PRIu64 ")\n",
                (long)getpid(), tid, task->begin, task->end);
    }
    for (uint64_t i = task->begin; i < task->end; ++i) {
        uint64_t key = c->seed + i;
        uint64_t state = next_random(&key);
        uint64_t a = c->score1;
        uint64_t b = c->score2;
        for (uint64_t j = 0; j < c->rounds; ++j) {
            a += dice_value(&state);
            a += dice_value(&state);
            b += dice_value(&state);
            b += dice_value(&state);
        }
        if (a > b) ++local.wins1;
        else if (a < b) ++local.wins2;
        else ++local.draws;
    }
    task->result = local;
    return NULL;
}

int simulate(const Config *config, Result *result)
{
    size_t p = config->threads;
    Task *tasks = calloc(p, sizeof(*tasks));
    pthread_t *ids = calloc(p, sizeof(*ids));
    if (!tasks || !ids) {
        fprintf(stderr, "cannot allocate thread data\n");
        free(tasks);
        free(ids);
        return -1;
    }
    uint64_t offset = 0;
    for (size_t i = 0; i < p; ++i) {
        uint64_t count = config->experiments / p + (i < config->experiments % p);
        tasks[i].config = config;
        tasks[i].begin = offset;
        tasks[i].end = offset + count;
        offset += count;
    }
    size_t created = 0;
    int failed = 0;
    for (size_t i = 1; i < p; ++i) {
        int error = pthread_create(&ids[i], NULL, run_task, &tasks[i]);
        if (error) {
            fprintf(stderr, "pthread_create: %s\n", strerror(error));
            failed = 1;
            break;
        }
        ++created;
    }
    if (!failed) run_task(&tasks[0]);
    for (size_t i = 1; i <= created; ++i) {
        int error = pthread_join(ids[i], NULL);
        if (error) {
            fprintf(stderr, "pthread_join: %s\n", strerror(error));
            exit(EXIT_FAILURE);
        }
    }
    *result = (Result){0, 0, 0};
    if (!failed) {
        for (size_t i = 0; i < p; ++i) {
            result->wins1 += tasks[i].result.wins1;
            result->wins2 += tasks[i].result.wins2;
            result->draws += tasks[i].result.draws;
        }
    }
    free(ids);
    free(tasks);
    return failed ? -1 : 0;
}
