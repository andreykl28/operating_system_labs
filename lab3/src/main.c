#define _POSIX_C_SOURCE 200809L
#include "simulation.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int number(const char *text, uint64_t *value)
{
    if (!*text) return -1;
    for (const char *p = text; *p; ++p)
        if (*p < '0' || *p > '9') return -1;
    errno = 0;
    char *end;
    unsigned long long parsed = strtoull(text, &end, 10);
    if (errno || *end || parsed > UINT64_MAX) return -1;
    *value = (uint64_t)parsed;
    return 0;
}

static void usage(const char *name)
{
    fprintf(stderr, "Usage: %s --threads P [--seed S] [--verbose] K TURN SCORE1 SCORE2 N\n"
            "TURN is the next round (1..K+1); scores are after TURN-1 rounds.\n"
            "P includes the main thread. K: 1..1000000; P: 1..1024; N > 0.\n", name);
}

int main(int argc, char **argv)
{
    Config c = {0};
    c.seed = 42;
    uint64_t values[5];
    size_t n = 0;
    int have_threads = 0, have_seed = 0;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--help")) {
            usage(argv[0]);
            return 0;
        }
        if (!strcmp(argv[i], "--verbose")) {
            c.verbose = 1;
        } else if (!strcmp(argv[i], "--threads") || !strcmp(argv[i], "--seed")) {
            int threads = !strcmp(argv[i], "--threads");
            uint64_t value;
            if (++i == argc || number(argv[i], &value)) goto invalid;
            if (threads) {
                if (have_threads || value == 0 || value > 1024) goto invalid;
                c.threads = (size_t)value;
                have_threads = 1;
            } else {
                if (have_seed) goto invalid;
                c.seed = value;
                have_seed = 1;
            }
        } else {
            if (n == 5 || number(argv[i], &values[n])) goto invalid;
            ++n;
        }
    }
    if (!have_threads || n != 5) goto invalid;
    uint64_t k = values[0], turn = values[1];
    if (!k || k > 1000000 || !turn || turn > k + 1 || !values[4]) goto invalid;
    uint64_t played = turn - 1;
    if (values[2] < 2 * played || values[2] > 12 * played ||
        values[3] < 2 * played || values[3] > 12 * played) goto invalid;
    c.rounds = k - played;
    c.score1 = values[2];
    c.score2 = values[3];
    c.experiments = values[4];
    if (c.threads > c.experiments) c.threads = (size_t)c.experiments;
    struct timespec start, end;
    if (clock_gettime(CLOCK_MONOTONIC, &start)) {
        perror("clock_gettime");
        return 1;
    }
    Result result;
    if (simulate(&c, &result)) return 1;
    if (clock_gettime(CLOCK_MONOTONIC, &end)) {
        perror("clock_gettime");
        return 1;
    }
    double elapsed = (double)(end.tv_sec - start.tv_sec) +
                     (double)(end.tv_nsec - start.tv_nsec) / 1e9;
    printf("threads=%zu\nexperiments=%" PRIu64 "\nseed=%" PRIu64 "\n"
           "wins1=%" PRIu64 "\nwins2=%" PRIu64 "\ndraws=%" PRIu64 "\n"
           "p1=%.9f\np2=%.9f\np_draw=%.9f\nseconds=%.9f\n",
           c.threads, c.experiments, c.seed, result.wins1, result.wins2, result.draws,
           (double)result.wins1 / c.experiments, (double)result.wins2 / c.experiments,
           (double)result.draws / c.experiments, elapsed);
    if (fflush(stdout) == EOF) {
        perror("stdout");
        return 1;
    }
    return 0;
invalid:
    fprintf(stderr, "invalid arguments or impossible scores\n");
    usage(argv[0]);
    return 1;
}
