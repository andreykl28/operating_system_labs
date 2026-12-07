#define _POSIX_C_SOURCE 200809L

#include "cli.h"

#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

static const char separators[] = " \t\r\n\v\f";

static int read_number(char **state, long *number)
{
    char *token = strtok_r(NULL, separators, state);
    if (token == NULL) return -1;

    char *end;
    errno = 0;
    long value = strtol(token, &end, 10);
    if (errno != 0 || end == token || *end != '\0') return -1;
    *number = value;
    return 0;
}

static int translate(Translation translation, char **state)
{
    long value;
    if (read_number(state, &value) == -1 || strtok_r(NULL, separators, state) != NULL) {
        fprintf(stderr, "Expected: 1 INTEGER\n");
        return -1;
    }

    char *result = translation(value);
    if (result == NULL) {
        perror("translation");
        return -1;
    }
    puts(result);
    free(result);
    return 0;
}

static int sort_values(SortArray sort, char **state)
{
    long count;
    if (read_number(state, &count) == -1 || count < 0 || count > INT_MAX ||
        (size_t)count >= SIZE_MAX / sizeof(int)) {
        fprintf(stderr, "Expected: 2 LENGTH VALUE ...\n");
        return -1;
    }

    size_t length = (size_t)count;
    int *array = malloc((length + 1) * sizeof(*array));
    if (array == NULL) {
        perror("allocate sorting input");
        return -1;
    }
    array[0] = (int)length;
    for (size_t i = 1; i <= length; ++i) {
        long value;
        if (read_number(state, &value) == -1 || value < INT_MIN || value > INT_MAX) {
            fprintf(stderr, "Expected %zu values of type int\n", length);
            free(array);
            return -1;
        }
        array[i] = (int)value;
    }
    if (strtok_r(NULL, separators, state) != NULL) {
        fprintf(stderr, "Expected exactly %zu values\n", length);
        free(array);
        return -1;
    }

    int *sorted = sort(array);
    if (sorted == NULL) {
        perror("Sort");
        free(array);
        return -1;
    }
    for (size_t i = 1; i <= length; ++i) {
        printf("%s%d", i == 1 ? "" : " ", sorted[i]);
    }
    putchar('\n');
    free(array);
    return 0;
}

static int run_command(char *line, Contracts *contracts,
                       SwitchImplementation switch_implementation, void *context)
{
    char *state = NULL;
    char *command = strtok_r(line, separators, &state);
    if (command == NULL) return 0;
    if (strcmp(command, "1") == 0) return translate(contracts->translation, &state);
    if (strcmp(command, "2") == 0) return sort_values(contracts->sort, &state);
    if (strcmp(command, "0") == 0 && strtok_r(NULL, separators, &state) == NULL) {
        if (switch_implementation != NULL) return switch_implementation(contracts, context);
        fprintf(stderr, "Only program2 can switch libraries\n");
        return -1;
    }
    fprintf(stderr, "Expected a command: 0, 1 or 2\n");
    return -1;
}

int run_commands(Contracts *contracts, SwitchImplementation switch_implementation,
                 void *context)
{
    char *line = NULL;
    size_t capacity = 0;
    int status = EXIT_SUCCESS;
    ssize_t length;
    while ((length = getline(&line, &capacity, stdin)) >= 0) {
        if (memchr(line, '\0', (size_t)length) != NULL) {
            fprintf(stderr, "Invalid null byte in input\n");
            status = EXIT_FAILURE;
        } else if (run_command(line, contracts, switch_implementation, context) == -1) {
            status = EXIT_FAILURE;
        }
        if (fflush(stdout) == EOF || ferror(stdout)) {
            perror("stdout");
            free(line);
            return EXIT_FAILURE;
        }
    }
    if (!feof(stdin) || ferror(stdin)) {
        perror("getline");
        status = EXIT_FAILURE;
    }
    free(line);
    return status;
}
