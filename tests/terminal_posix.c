/* Run GLC with a 48-column stderr PTY. Forward the terminal transcript to
   the test runner and release the blocking FIFO after two progress frames. */
#define _XOPEN_SOURCE 700
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int release_fifo(const char *path) {
    int fd = open(path, O_WRONLY | O_NONBLOCK);
    if (fd < 0) {
        return -1;
    }
    const char data[] = "last line\n";
    ssize_t written = write(fd, data, sizeof data - 1);
    close(fd);
    return written == (ssize_t)(sizeof data - 1) ? 0 : -1;
}

static int observe(int master, const char *label, const char *gate) {
    char transcript[16384];
    size_t used = 0;
    struct timespec start, now;
    clock_gettime(CLOCK_MONOTONIC, &start);
    for (;;) {
        clock_gettime(CLOCK_MONOTONIC, &now);
        if (now.tv_sec - start.tv_sec >= 12 || used == sizeof transcript - 1) {
            fprintf(stderr, "Timed out or exceeded the terminal transcript limit\n");
            return -1;
        }
        struct pollfd p = {master, POLLIN, 0};
        int ready = poll(&p, 1, 100);
        if (ready < 0 && errno != EINTR) {
            return -1;
        }
        if (ready <= 0) {
            continue;
        }
        ssize_t size = read(master, transcript + used, sizeof transcript - used - 1);
        if (size == 0 || (size < 0 && errno == EIO)) {
            return gate ? -1 : 0;
        }
        if (size < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        fwrite(transcript + used, 1, (size_t)size, stderr);
        used += (size_t)size;
        transcript[used] = 0;
        if (gate) {
            char *first = strstr(transcript, label);
            if (first && strstr(first + strlen(label), label)) {
                if (release_fifo(gate) < 0) {
                    return -1;
                }
                gate = NULL;
            }
        }
    }
}

int main(int argc, char **argv) {
    if (argc != 2 && argc != 4) {
        return 2;
    }
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || grantpt(master) < 0 || unlockpt(master) < 0) {
        perror("open terminal");
        return 2;
    }
    char *name = ptsname(master);
    int slave = name ? open(name, O_RDWR | O_NOCTTY) : -1;
    struct winsize size = {.ws_row = 24, .ws_col = 48};
    if (slave < 0 || ioctl(slave, TIOCSWINSZ, &size) < 0) {
        perror("configure terminal");
        return 2;
    }
    pid_t child = fork();
    if (child < 0) {
        return 2;
    }
    if (child == 0) {
        setpgid(0, 0);
        if (dup2(slave, STDERR_FILENO) < 0) {
            _exit(2);
        }
        close(slave);
        close(master);
        execl(argv[1], argv[1], (char *)NULL);
        _exit(2);
    }
    setpgid(child, child);
    close(slave);
    int observed = observe(master, argc == 4 ? argv[2] : NULL, argc == 4 ? argv[3] : NULL);
    if (observed < 0) {
        kill(-child, SIGKILL);
    }
    close(master);
    int status;
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) {
            return 2;
        }
    }
    return observed == 0 && WIFEXITED(status) ? WEXITSTATUS(status) : 2;
}
