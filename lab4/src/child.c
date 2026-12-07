#define _POSIX_C_SOURCE 200809L

#include "ipc.h"

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>

static int write_all(const char *line, size_t length)
{
    while (length != 0) {
        ssize_t written = write(STDOUT_FILENO, line, length);
        if (written == -1) {
            if (errno == EINTR) continue;
            perror("write output");
            return -1;
        }
        if (written == 0) {
            fprintf(stderr, "write output made no progress\n");
            return -1;
        }
        line += written;
        length -= (size_t)written;
    }
    return 0;
}

static void reverse_line(char *line, size_t length)
{
    if (length > 0 && line[length - 1] == '\n') --length;
    for (size_t i = 0; i < length / 2; ++i) {
        size_t other = length - i - 1;
        char temporary = line[i];
        line[i] = line[other];
        line[other] = temporary;
    }
}

static int append_block(char **line, size_t *length, size_t *capacity, const Channel *channel)
{
    if (channel->size == 0 || channel->size > BLOCK_SIZE ||
        channel->size > SIZE_MAX - *length) {
        fprintf(stderr, "Invalid block size\n");
        return -1;
    }
    size_t needed = *length + channel->size;
    if (needed > *capacity) {
        size_t new_capacity = *capacity <= SIZE_MAX / 2 ? *capacity * 2 : needed;
        if (new_capacity < needed) new_capacity = needed;
        char *buffer = realloc(*line, new_capacity);
        if (buffer == NULL) {
            perror("realloc line");
            return -1;
        }
        *line = buffer;
        *capacity = new_capacity;
    }
    memcpy(*line + *length, channel->data, channel->size);
    *length = needed;
    return 0;
}

static int receive_lines(Channel *channel)
{
    char *line = NULL;
    size_t length = 0, capacity = 0;
    int result = -1;
    for (;;) {
        int ready;
        do {
            ready = sem_wait(&channel->ready);
        } while (ready == -1 && errno == EINTR);
        if (ready == -1) {
            perror("sem_wait ready");
            break;
        }
        if (channel->kind == BLOCK_EOF) {
            if (length == 0 && channel->size == 0) result = 0;
            else fprintf(stderr, "EOF inside a line\n");
            break;
        }
        if (channel->kind != BLOCK_DATA && channel->kind != BLOCK_LAST) {
            fprintf(stderr, "Unknown block type\n");
            break;
        }
        if (append_block(&line, &length, &capacity, channel) == -1) break;
        if (channel->kind == BLOCK_LAST) {
            reverse_line(line, length);
            if (write_all(line, length) == -1) break;
            length = 0;
        }
        if (sem_post(&channel->processed) == -1) {
            perror("sem_post processed");
            break;
        }
    }
    free(line);
    return result;
}

static int mapping_descriptor(const char *argument)
{
    char *end;
    errno = 0;
    long fd = strtol(argument, &end, 10);
    if (errno || end == argument || *end || fd <= STDERR_FILENO || fd > INT_MAX) {
        fprintf(stderr, "Invalid mapping descriptor\n");
        return -1;
    }
    struct stat info;
    if (fstat((int)fd, &info) == -1) {
        perror("fstat mapping");
        return -1;
    }
    if (!S_ISREG(info.st_mode) || info.st_size != (off_t)sizeof(Shared)) {
        fprintf(stderr, "Invalid mapping file\n");
        return -1;
    }
    return (int)fd;
}

int main(int argc, char **argv)
{
    if (argc != 3 || (strcmp(argv[2], "0") != 0 && strcmp(argv[2], "1") != 0)) {
        fprintf(stderr, "Usage: child MAPPING_FD SLOT\n");
        return EXIT_FAILURE;
    }
    size_t slot = (size_t)(argv[2][0] - '0');
    int fd = mapping_descriptor(argv[1]);
    if (fd == -1) return EXIT_FAILURE;
    Shared *shared = map_shared_file(fd);
    int result = close_checked(fd);
    if (shared == NULL) return EXIT_FAILURE;

    /* Check the parent again after registering the signal to cover the race. */
    if (prctl(PR_SET_PDEATHSIG, (unsigned long)SIGKILL, 0UL, 0UL, 0UL) == -1) {
        perror("prctl PR_SET_PDEATHSIG");
        result = -1;
    } else if (getppid() != shared->parent_pid) {
        fprintf(stderr, "Parent exited before child startup\n");
        result = -1;
    }
    if (result == 0) {
        Channel *channel = &shared->channels[slot];
        fprintf(stderr, "Child %zu PID: %ld (parent %ld)\n", slot + 1,
                (long)getpid(), (long)shared->parent_pid);
        if (sem_post(&channel->processed) == -1) {
            perror("sem_post startup");
            result = -1;
        } else {
            result = receive_lines(channel);
        }
    }
    if (unmap_shared_file(shared) == -1) result = -1;
    if (close_checked(STDOUT_FILENO) == -1) result = -1;
    return result == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
