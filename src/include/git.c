#define _POSIX_C_SOURCE 200809L
#include "internal.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

#ifdef _WIN32
/* Quote one argv element according to the Windows C runtime rules, including
   backslashes immediately before a quote or the closing delimiter. */
static void quote_arg(Buffer *cmd, const char *s) {
    if (cmd->size) {
        append(cmd, " ", 1);
    }
    append(cmd, "\"", 1);
    while (*s) {
        size_t slashes = strspn(s, "\\");
        s += slashes;
        size_t copies = (*s == '"' || !*s) ? 2 * slashes : slashes;
        for (size_t j = 0; j < copies; ++j) {
            append(cmd, "\\", 1);
        }
        if (!*s) {
            break;
        }
        if (*s == '"') {
            append(cmd, "\\", 1);
        }
        append(cmd, s++, 1);
    }
    append(cmd, "\"", 1);
}

typedef struct {
    HANDLE pipe;
    Buffer *buffer;
    DWORD error;
} Capture;
static unsigned __stdcall drain(void *arg) {
    Capture *c = arg;
    unsigned char block[16384];
    DWORD size;
    while (ReadFile(c->pipe, block, sizeof block, &size, NULL)) {
        if (size) {
            append(c->buffer, block, size);
        }
    }
    DWORD error = GetLastError();
    if (error != ERROR_BROKEN_PIPE && error != ERROR_HANDLE_EOF) {
        c->error = error;
    }
    return 0;
}

static int launch(char **argv, Buffer *out, Buffer *err) {
    SECURITY_ATTRIBUTES inherit = {sizeof inherit, NULL, TRUE};
    HANDLE rd[2] = {NULL, NULL}, wr[2] = {NULL, NULL}, input = NULL, thread = NULL;
    PROCESS_INFORMATION child = {0};
    STARTUPINFOEXW startup = {0};
    bool attributes_ready = false;
    DWORD failure = 0, code = 0;
    Buffer command = {0};
    for (size_t i = 0; argv[i]; ++i) {
        quote_arg(&command, argv[i]);
    }
    wchar_t *cmd = wide((char *)command.data);
    wchar_t *application = NULL;
    if (!cmd) {
        failure = ERROR_NO_UNICODE_TRANSLATION;
        goto done;
    }
    const wchar_t *path = _wgetenv(L"PATH");
    DWORD size = path && *path ? SearchPathW(path, L"git.exe", NULL, 0, NULL, NULL) : 0;
    if (!size) {
        failure = ERROR_FILE_NOT_FOUND;
        goto done;
    }
    application = calloc((size_t)size + 1, sizeof *application);
    if (!application) {
        failure = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }
    if (!SearchPathW(path, L"git.exe", NULL, size + 1, application, NULL)) {
        failure = GetLastError();
        goto done;
    }
    for (int i = 0; i < 2; ++i) {
        if (!CreatePipe(&rd[i], &wr[i], &inherit, 0) ||
            !SetHandleInformation(rd[i], HANDLE_FLAG_INHERIT, 0)) {
            failure = GetLastError();
            goto done;
        }
    }
    HANDLE parent = GetCurrentProcess();
    if (!DuplicateHandle(parent, GetStdHandle(STD_INPUT_HANDLE), parent, &input, 0, TRUE,
                         DUPLICATE_SAME_ACCESS)) {
        input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (input == INVALID_HANDLE_VALUE) {
            failure = GetLastError();
            goto done;
        }
    }
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &bytes);
    startup.lpAttributeList = malloc(bytes);
    if (!startup.lpAttributeList) {
        failure = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }
    if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &bytes)) {
        failure = GetLastError();
        goto done;
    }
    attributes_ready = true;
    HANDLE inherited[] = {input, wr[0], wr[1]};
    if (!UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   inherited, sizeof inherited, NULL, NULL)) {
        failure = GetLastError();
        goto done;
    }
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input;
    startup.StartupInfo.hStdOutput = wr[0];
    startup.StartupInfo.hStdError = wr[1];
    if (!CreateProcessW(application, cmd, NULL, NULL, TRUE, EXTENDED_STARTUPINFO_PRESENT, NULL, NULL,
                        &startup.StartupInfo, &child)) {
        failure = GetLastError();
        goto done;
    }
    CloseHandle(wr[0]);
    wr[0] = NULL;
    CloseHandle(wr[1]);
    wr[1] = NULL;
    Capture errors = {rd[1], err, 0}, output = {rd[0], out, 0};
    thread = (HANDLE)_beginthreadex(NULL, 0, drain, &errors, 0, NULL);
    if (!thread) {
        failure = ERROR_NOT_ENOUGH_MEMORY;
        TerminateProcess(child.hProcess, 1);
        goto done;
    }
    drain(&output);
    WaitForSingleObject(thread, INFINITE);
    failure = output.error ? output.error : errors.error;
    if (WaitForSingleObject(child.hProcess, INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(child.hProcess, &code)) {
        failure = GetLastError();
    }
done:
    for (int i = 0; i < 2; ++i) {
        if (rd[i]) {
            CloseHandle(rd[i]);
        }
        if (wr[i]) {
            CloseHandle(wr[i]);
        }
    }
    if (input && input != INVALID_HANDLE_VALUE) {
        CloseHandle(input);
    }
    if (thread) {
        CloseHandle(thread);
    }
    if (child.hThread) {
        CloseHandle(child.hThread);
    }
    if (child.hProcess) {
        CloseHandle(child.hProcess);
    }
    if (attributes_ready) {
        DeleteProcThreadAttributeList(startup.lpAttributeList);
    }
    free(startup.lpAttributeList);
    free(application);
    free(cmd);
    clear_buffer(&command);
    if (failure) {
        windows_error(failure);
        return -1;
    }
    return code ? 1 : 0;
}

#else

static int launch(char **argv, Buffer *out, Buffer *err) {
    int ends[2][2] = {{-1, -1}, {-1, -1}}, error = 0, status = 0;
    pid_t pid;
    posix_spawn_file_actions_t actions;
    if ((error = posix_spawn_file_actions_init(&actions))) {
        os_error(error);
        return -1;
    }
    for (int i = 0; i < 2 && !error; ++i) {
        if (pipe(ends[i]) < 0) {
            error = errno;
            break;
        }
        // A caller may have closed a standard descriptor before starting GLC.
        // Keep all of our pipe descriptors outside the child's stdio slots.
        for (int j = 0; j < 2; ++j) {
            if (ends[i][j] < 3) {
                int moved = fcntl(ends[i][j], F_DUPFD_CLOEXEC, 3);
                if (moved < 0) {
                    error = errno;
                    break;
                }
                close(ends[i][j]);
                ends[i][j] = moved;
            }
        }
        if (error) {
            break;
        }
        error = posix_spawn_file_actions_adddup2(&actions, ends[i][1], STDOUT_FILENO + i);
        if (!error) {
            error = posix_spawn_file_actions_addclose(&actions, ends[i][0]);
        }
        if (!error) {
            error = posix_spawn_file_actions_addclose(&actions, ends[i][1]);
        }
    }
    if (!error) {
        error = posix_spawnp(&pid, "git", &actions, NULL, argv, environ);
    }
    posix_spawn_file_actions_destroy(&actions);
    for (int i = 0; i < 2; ++i) {
        if (ends[i][1] >= 0) {
            close(ends[i][1]);
        }
    }
    if (error) {
        for (int i = 0; i < 2; ++i) {
            if (ends[i][0] >= 0) {
                close(ends[i][0]);
            }
        }
        char detail[256];
        snprintf(detail, sizeof detail, "[Errno %d] %s: 'git'", error, strerror(error));
        message(detail);
        return -1;
    }
    struct pollfd pipes[2] = {{ends[0][0], POLLIN, 0}, {ends[1][0], POLLIN, 0}};
    Buffer *buffers[] = {out, err};
    while (pipes[0].fd >= 0 || pipes[1].fd >= 0) {
        if (poll(pipes, 2, -1) < 0) {
            if (errno == EINTR) {
                continue;
            }
            error = errno;
            break;
        }
        for (int i = 0; i < 2; ++i) {
            if (pipes[i].revents) {
                unsigned char block[16384];
                ssize_t n = read(pipes[i].fd, block, sizeof block);
                if (n > 0) {
                    append(buffers[i], block, (size_t)n);
                } else if (n == 0 || errno != EINTR) {
                    if (n < 0) {
                        error = errno;
                    }
                    close(pipes[i].fd);
                    pipes[i].fd = -1;
                }
            }
        }
    }
    for (int i = 0; i < 2; ++i) {
        if (pipes[i].fd >= 0) {
            close(pipes[i].fd);
        }
    }
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) {
            continue;
        }
        error = errno;
        break;
    }
    if (error) {
        os_error(error);
        return -1;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : 1;
}
#endif

int32_t glc_git(const unsigned char *arguments, size_t length) {
    Buffer raw = decode_path(arguments, length), out = {0}, err = {0}, names = {0};
    size_t argc = 0;
    for (size_t i = 0; i < raw.size; ++i) {
        if (!raw.data[i]) {
            ++argc;
        }
    }
    if (!argc || raw.data[raw.size - 1] != 0) {
        clear_buffer(&raw);
        os_error(EINVAL);
        return -1;
    }
    char **argv = calloc(argc + 2, sizeof *argv);
    if (!argv) {
        clear_buffer(&raw);
        os_error(ENOMEM);
        return -1;
    }
    argv[0] = "git";
    size_t at = 0;
    for (size_t i = 1; i <= argc; ++i) {
        argv[i] = (char *)raw.data + at;
        at += strlen(argv[i]) + 1;
    }
    int status = launch(argv, &out, &err);
    free(argv);
    clear_buffer(&raw);
    if (status == 0) {
        encode_path(&names, out.data, out.size);
        publish(&names);
    }
    if (status > 0) {
        publish_utf8(err.data, err.size);
    }
    clear_buffer(&out);
    clear_buffer(&err);
    return status;
}
