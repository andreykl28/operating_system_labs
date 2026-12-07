#define _POSIX_C_SOURCE 200809L

#include "ipc.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int read_path(char **path, size_t *capacity, size_t index)
{
    fprintf(stderr, "Enter filename for child%zu: ", index + 1);
    ssize_t length = getline(path, capacity, stdin);
    if (length < 0) {
        if (feof(stdin)) fprintf(stderr, "Missing output filename\n");
        else perror("getline");
        return -1;
    }
    if ((*path)[length - 1] == '\n') (*path)[--length] = '\0';
    if (length == 0 || memchr(*path, '\0', (size_t)length)) {
        fprintf(stderr, "Invalid output filename\n");
        return -1;
    }
    return 0;
}

static int prepare_outputs(const char *first, const char *second, int outputs[CHANNELS])
{
    const char *paths[CHANNELS] = {first, second};
    struct stat info[CHANNELS];
    for (size_t i = 0; i < CHANNELS; ++i) {
        outputs[i] = open(paths[i], O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
        if (outputs[i] == -1) {
            perror(paths[i]);
            return -1;
        }
        if (fstat(outputs[i], &info[i]) == -1) {
            perror("fstat output");
            return -1;
        }
    }
    if (info[0].st_dev == info[1].st_dev && info[0].st_ino == info[1].st_ino) {
        fprintf(stderr, "The output files must be distinct\n");
        return -1;
    }
    for (size_t i = 0; i < CHANNELS; ++i) {
        if (S_ISREG(info[i].st_mode) && ftruncate(outputs[i], 0) == -1) {
            perror("ftruncate output");
            return -1;
        }
    }
    return 0;
}

static int create_shared_file(void)
{
    char path[] = "/tmp/os-lab4-XXXXXX";
    int fd = mkstemp(path);
    if (fd == -1) {
        perror("mkstemp");
        return -1;
    }
    if (unlink(path) == -1 || ftruncate(fd, (off_t)sizeof(Shared)) == -1) {
        perror("prepare temporary mapping");
        close_checked(fd);
        return -1;
    }
    /* The mapping descriptor must survive exec and stdout redirection. */
    if (fd < STDERR_FILENO + 1) {
        int copy = fcntl(fd, F_DUPFD, STDERR_FILENO + 1);
        if (copy == -1) perror("fcntl F_DUPFD");
        if (close_checked(fd) == -1 && copy != -1) {
            close_checked(copy);
            return -1;
        }
        fd = copy;
    }
    return fd;
}

static int init_channel(Channel *channel)
{
    if (sem_init(&channel->ready, 1, 0) == -1) {
        perror("sem_init ready");
        return -1;
    }
    if (sem_init(&channel->processed, 1, 0) == -1) {
        perror("sem_init processed");
        if (sem_destroy(&channel->ready) == -1) perror("sem_destroy ready");
        return -1;
    }
    return 0;
}

static pid_t start_child(int map_fd, int output, size_t slot)
{
    char fd_text[32];
    char slot_text[2] = {(char)('0' + slot), '\0'};
    snprintf(fd_text, sizeof(fd_text), "%d", map_fd);
    pid_t pid = fork();
    if (pid == -1) perror("fork");
    if (pid != 0) return pid;

    if (output == STDOUT_FILENO) {
        if (fcntl(output, F_SETFD, 0) == -1) {
            perror("fcntl stdout");
            _exit(1);
        }
    } else if (dup2(output, STDOUT_FILENO) == -1) {
        perror("dup2 stdout");
        _exit(1);
    }
    execl("./child", "child", fd_text, slot_text, (char *)NULL);
    perror("exec ./child");
    _exit(1);
}

/* 1: reaped successfully, 0: still running, -1: error or unsuccessful exit. */
static int wait_child(pid_t *pid, int options)
{
    int status;
    pid_t waited;
    do {
        waited = waitpid(*pid, &status, options);
    } while (waited == -1 && errno == EINTR);

    if (waited == -1) {
        if (errno == ECHILD) *pid = -1;
        perror("waitpid");
        return -1;
    }
    if (waited == 0) return 0;
    *pid = -1;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 1 : -1;
}

static int wait_processed(Channel *channel, pid_t *pid)
{
    for (;;) {
        struct timespec deadline;
        if (clock_gettime(CLOCK_REALTIME, &deadline) == -1) {
            perror("clock_gettime");
            return -1;
        }
        ++deadline.tv_sec;
        int result;
        do {
            result = sem_timedwait(&channel->processed, &deadline);
        } while (result == -1 && errno == EINTR);
        if (result == 0) return 0;
        if (errno != ETIMEDOUT) {
            perror("sem_timedwait");
            return -1;
        }
        if (wait_child(pid, WNOHANG) != 0) {
            fprintf(stderr, "Child exited before its acknowledgement\n");
            return -1;
        }
    }
}

static int send_line(Channel *channel, pid_t *pid, const char *line, size_t length)
{
    for (size_t offset = 0; offset < length;) {
        size_t count = length - offset;
        if (count > BLOCK_SIZE) count = BLOCK_SIZE;
        memcpy(channel->data, line + offset, count);
        offset += count;
        channel->size = count;
        channel->kind = offset == length ? BLOCK_LAST : BLOCK_DATA;
        if (sem_post(&channel->ready) == -1) {
            perror("sem_post ready");
            return -1;
        }
        if (wait_processed(channel, pid) == -1) return -1;
    }
    return 0;
}

static int dispatch(Shared *shared, pid_t children[CHANNELS], char **line, size_t *capacity)
{
    size_t slot = 0;
    ssize_t length;
    while ((length = getline(line, capacity, stdin)) >= 0) {
        if (send_line(&shared->channels[slot], &children[slot], *line, (size_t)length) == -1)
            return -1;
        slot ^= 1;
    }
    if (!feof(stdin) || ferror(stdin)) {
        perror("getline");
        return -1;
    }
    for (size_t i = 0; i < CHANNELS; ++i) {
        Channel *channel = &shared->channels[i];
        channel->size = 0;
        channel->kind = BLOCK_EOF;
        if (sem_post(&channel->ready) == -1) {
            perror("sem_post EOF");
            return -1;
        }
    }
    for (size_t i = 0; i < CHANNELS; ++i) {
        if (wait_child(&children[i], 0) != 1) {
            fprintf(stderr, "Child %zu failed\n", i + 1);
            return -1;
        }
    }
    return 0;
}

int main(void)
{
    char *line = NULL, *second = NULL;
    size_t capacity = 0, second_capacity = 0, initialized = 0;
    int outputs[CHANNELS] = {-1, -1};
    pid_t children[CHANNELS] = {-1, -1};
    int map_fd = -1;
    Shared *shared = NULL;
    int result = EXIT_FAILURE;

    fprintf(stderr, "Parent PID: %ld\n", (long)getpid());
    if (read_path(&line, &capacity, 0) == -1 ||
        read_path(&second, &second_capacity, 1) == -1 ||
        prepare_outputs(line, second, outputs) == -1)
        goto cleanup;

    map_fd = create_shared_file();
    if (map_fd == -1 || (shared = map_shared_file(map_fd)) == NULL) goto cleanup;
    shared->parent_pid = getpid();
    for (; initialized < CHANNELS; ++initialized) {
        if (init_channel(&shared->channels[initialized]) == -1) goto cleanup;
    }
    for (size_t i = 0; i < CHANNELS; ++i) {
        children[i] = start_child(map_fd, outputs[i], i);
        if (children[i] == -1) goto cleanup;
    }
    for (size_t i = 0; i < CHANNELS; ++i) {
        if (wait_processed(&shared->channels[i], &children[i]) == -1) goto cleanup;
    }

    fprintf(stderr, "Enter lines (Ctrl+D to finish):\n");
    if (dispatch(shared, children, &line, &capacity) == 0) result = EXIT_SUCCESS;

cleanup:
    for (size_t i = 0; i < CHANNELS; ++i) {
        if (children[i] > 0 && kill(children[i], SIGKILL) == -1 && errno != ESRCH)
            perror("kill child");
    }
    for (size_t i = 0; i < CHANNELS; ++i) {
        if (children[i] > 0) wait_child(&children[i], 0);
        if (outputs[i] != -1 && close_checked(outputs[i]) == -1) result = EXIT_FAILURE;
    }
    for (size_t i = 0; i < initialized; ++i) {
        if (sem_destroy(&shared->channels[i].ready) == -1) {
            perror("sem_destroy ready");
            result = EXIT_FAILURE;
        }
        if (sem_destroy(&shared->channels[i].processed) == -1) {
            perror("sem_destroy processed");
            result = EXIT_FAILURE;
        }
    }
    if (shared && unmap_shared_file(shared) == -1) result = EXIT_FAILURE;
    if (map_fd != -1 && close_checked(map_fd) == -1) result = EXIT_FAILURE;
    free(second);
    free(line);
    if (result == EXIT_SUCCESS) fprintf(stderr, "Parent: done\n");
    return result;
}
