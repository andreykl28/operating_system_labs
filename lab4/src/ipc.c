#define _POSIX_C_SOURCE 200809L

#include "ipc.h"

#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>

Shared *map_shared_file(int fd)
{
    void *memory = mmap(NULL, sizeof(Shared), PROT_READ | PROT_WRITE,
                        MAP_SHARED, fd, 0);
    if (memory == MAP_FAILED) {
        perror("mmap");
        return NULL;
    }
    return memory;
}

int unmap_shared_file(Shared *shared)
{
    if (munmap(shared, sizeof(*shared)) == -1) {
        perror("munmap");
        return -1;
    }
    return 0;
}

int close_checked(int fd)
{
    if (close(fd) == -1) {
        perror("close");
        return -1;
    }
    return 0;
}
