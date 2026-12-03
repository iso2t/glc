#define _POSIX_C_SOURCE 200809L
#include "internal.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#include <process.h>
static SRWLOCK mutex = SRWLOCK_INIT;
static HANDLE worker, stopped;
static void lock(void) {
    AcquireSRWLockExclusive(&mutex);
}
static void unlock(void) {
    ReleaseSRWLockExclusive(&mutex);
}
static bool wait_stop(unsigned ms) {
    return WaitForSingleObject(stopped, ms) != WAIT_TIMEOUT;
}
static unsigned columns(bool use_stdout) {
    CONSOLE_SCREEN_BUFFER_INFO info;
    return GetConsoleScreenBufferInfo(GetStdHandle(use_stdout ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE),
                                      &info)
               ? (unsigned)(info.srWindow.Right - info.srWindow.Left + 1)
               : 80;
}
#else
#include <errno.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static pthread_t worker;
static bool stopped;
static void lock(void) {
    pthread_mutex_lock(&mutex);
}
static void unlock(void) {
    pthread_mutex_unlock(&mutex);
}
static bool wait_stop(unsigned ms) {
    struct timespec end;
    clock_gettime(CLOCK_REALTIME, &end);
    end.tv_nsec += (long)ms * 1000000L;
    if (end.tv_nsec >= 1000000000L) {
        end.tv_sec++;
        end.tv_nsec -= 1000000000L;
    }
    lock();
    while (!stopped && pthread_cond_timedwait(&wake, &mutex, &end) == 0) {
    }
    bool done = stopped;
    unlock();
    return done;
}
static unsigned columns(bool use_stdout) {
    struct winsize size;
    return ioctl(use_stdout ? STDOUT_FILENO : STDERR_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col
               ? size.ws_col
               : 80;
}
#endif

size_t glc_help_columns(void) {
    const char *env = getenv("COLUMNS");
    if (env) {
        char *end;
        long value = strtol(env, &end, 10);
        if (value > 0 && *end == '\0') {
            return (size_t)value;
        }
    }
    return columns(true);
}

static bool running;
static char stage[64];
static int64_t completed, total = -1;

void glc_progress(const unsigned char *text, size_t n, int64_t done, int64_t count) {
    if (n >= sizeof stage) {
        n = sizeof stage - 1;
    }
    lock();
    memcpy(stage, text, n);
    stage[n] = 0;
    completed = done;
    total = count;
    unlock();
}

static void grouped(char *out, int64_t value) {
    char digits[32];
    snprintf(digits, sizeof digits, "%" PRId64, value);
    size_t n = strlen(digits);
    for (size_t i = 0; i < n; ++i) {
        if (i && (n - i) % 3 == 0) {
            *out++ = ',';
        }
        *out++ = digits[i];
    }
    *out = 0;
}

static void animate(void) {
    if (wait_stop(400)) {
        return;
    }
    unsigned previous = 0, tick = 0;
    do {
        char label[sizeof stage], bar[15] = "              ", line[192];
        lock();
        memcpy(label, stage, sizeof stage);
        int64_t done = completed, count = total;
        unlock();
        if (count < 0) {
            unsigned offset = tick % 22;
            if (offset > 11) {
                offset = 22 - offset;
            }
            memcpy(bar + offset, "===", 3);
            snprintf(line, sizeof line, "[%s] %s", bar, label);
        } else {
            int filled = count ? (int)(14 * done / count) : 14;
            memset(bar, '=', (size_t)filled);
            if (filled < 14) {
                bar[filled] = "|/-\\"[tick % 4];
            }
            char a[32], b[32];
            grouped(a, done);
            grouped(b, count);
            snprintf(line, sizeof line, "[%s] %s (%s/%s %s)", bar, label, a, b,
                     count == 1 ? "file" : "files");
        }
        unsigned width = columns(false);
        width = (width ? width : 80) - 1;
        unsigned len = (unsigned)strlen(line);
        if (len > width) {
            line[len = width] = 0;
        }
        fprintf(stderr, "\r%-*s", (int)(previous < width ? previous : width), line);
        fflush(stderr);
        previous = len;
        ++tick;
    } while (!wait_stop(100));
    fprintf(stderr, "\r%*s\r", (int)previous, "");
    fflush(stderr);
}

#ifdef _WIN32
static unsigned __stdcall run(void *unused) {
    (void)unused;
    animate();
    return 0;
}
void glc_progress_start(void) {
    if (!_isatty(_fileno(stderr))) {
        return;
    }
    stopped = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (stopped) {
        worker = (HANDLE)_beginthreadex(NULL, 0, run, NULL, 0, NULL);
    }
    running = worker != NULL;
    if (!running && stopped) {
        CloseHandle(stopped);
    }
}
void glc_progress_stop(void) {
    if (!running) {
        return;
    }
    SetEvent(stopped);
    WaitForSingleObject(worker, INFINITE);
    CloseHandle(worker);
    CloseHandle(stopped);
    running = false;
}
#else
static void *run(void *unused) {
    (void)unused;
    animate();
    return NULL;
}
void glc_progress_start(void) {
    if (isatty(STDERR_FILENO)) {
        stopped = false;
        running = pthread_create(&worker, NULL, run, NULL) == 0;
    }
}
void glc_progress_stop(void) {
    if (!running) {
        return;
    }
    lock();
    stopped = true;
    pthread_cond_signal(&wake);
    unlock();
    pthread_join(worker, NULL);
    running = false;
}
#endif
