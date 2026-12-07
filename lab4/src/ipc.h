#ifndef IPC_H
#define IPC_H

#include <semaphore.h>
#include <stddef.h>
#include <sys/types.h>

enum { CHANNELS = 2, BLOCK_SIZE = 4096 };

typedef enum {
    BLOCK_DATA,
    BLOCK_LAST,
    BLOCK_EOF
} BlockKind;

typedef struct {
    sem_t ready;
    sem_t processed;
    BlockKind kind;
    size_t size;
    char data[BLOCK_SIZE];
} Channel;

typedef struct {
    pid_t parent_pid;
    Channel channels[CHANNELS];
} Shared;

Shared *map_shared_file(int fd);
int unmap_shared_file(Shared *shared);
int close_checked(int fd);

#endif
