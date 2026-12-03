/* Observe a slow clone in a private, hidden Windows console. Verify that
   progress is erased and Unicode extension names survive a legacy code page. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <wctype.h>

static HANDLE start(const wchar_t *exe, wchar_t *cmd, STARTUPINFOW *setup, DWORD flags) {
    PROCESS_INFORMATION process = {0};
    if (!CreateProcessW(exe, cmd, NULL, NULL, TRUE, flags, NULL, NULL, setup, &process)) {
        fprintf(stderr, "Could not launch console test process (%lu)\n", GetLastError());
        return NULL;
    }
    CloseHandle(process.hThread);
    return process.hProcess;
}

static int finish(HANDLE process, DWORD timeout) {
    if (!process) {
        return 2;
    }
    DWORD code = 2;
    if (WaitForSingleObject(process, timeout) == WAIT_OBJECT_0) {
        GetExitCodeProcess(process, &code);
    } else {
        TerminateProcess(process, 2);
        WaitForSingleObject(process, 2000);
    }
    CloseHandle(process);
    return (int)code;
}

static HANDLE launch_glc(const wchar_t *exe, const wchar_t *args, const wchar_t *path, HANDLE input,
                         HANDLE out, HANDLE error) {
    size_t count = wcslen(exe) + wcslen(args) + wcslen(path) + 10;
    wchar_t *cmd = calloc(count, sizeof *cmd);
    if (!cmd) {
        return NULL;
    }
    swprintf(cmd, count, L"\"%ls\" %ls \"%ls\"", exe, args, path);
    STARTUPINFOW setup = {.cb = sizeof setup,
                          .dwFlags = STARTF_USESTDHANDLES,
                          .hStdInput = input,
                          .hStdOutput = out,
                          .hStdError = error};
    HANDLE process = start(exe, cmd, &setup, 0);
    free(cmd);
    return process;
}

static bool screen(HANDLE console, wchar_t *text, DWORD size) {
    DWORD count = 0;
    if (!ReadConsoleOutputCharacterW(console, text, size - 1, (COORD){0, 0}, &count)) {
        return false;
    }
    while (count && iswspace(text[count - 1])) {
        --count;
    }
    text[count] = 0;
    return true;
}

static int observe(const wchar_t *exe, const wchar_t *url, const wchar_t *repo, const wchar_t *report) {
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof inherit, .bInheritHandle = TRUE};
    HANDLE console = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, NULL);
    HANDLE out = CreateFileW(report, GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, 0, NULL);
    HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                               OPEN_EXISTING, 0, NULL);
    if (console == INVALID_HANDLE_VALUE || out == INVALID_HANDLE_VALUE ||
        input == INVALID_HANDLE_VALUE || !SetConsoleOutputCP(437)) {
        return 2;
    }

    HANDLE clone = launch_glc(exe, L"", url, input, out, console);
    if (!clone) {
        return 2;
    }
    wchar_t text[4096], first[161] = L"";
    bool animated = false;
    ULONGLONG until = GetTickCount64() + 8000;
    while (GetTickCount64() < until && WaitForSingleObject(clone, 25) == WAIT_TIMEOUT) {
        if (!screen(console, text, 161)) {
            break;
        }
        if (wcsstr(text, L"Cloning repository")) {
            if (first[0] && wcscmp(first, text)) {
                animated = true;
                break;
            }
            wcscpy(first, text);
        }
    }
    const wchar_t *gate = _wgetenv(L"GLC_TEST_GATE");
    HANDLE released =
        gate ? CreateFileW(gate, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL)
             : INVALID_HANDLE_VALUE;
    if (released != INVALID_HANDLE_VALUE) {
        CloseHandle(released);
    }
    int status = finish(clone, 15000);
    CloseHandle(out);
    if (status || !animated || !screen(console, text, 161) || text[0]) {
        fprintf(stderr, "Clone failed, did not animate, or left text on the console (exit %d)\n",
                status);
        return 2;
    }
    status = finish(launch_glc(exe, L"--types", repo, input, console, console), 10000);
    if (status || !screen(console, text, 4096) || !wcsstr(text, L".\u00e9")) {
        fprintf(stderr, "Unicode extension missing from the console report\n");
        return 2;
    }
    CloseHandle(input);
    CloseHandle(console);
    return 0;
}

int wmain(int argc, wchar_t **argv) {
    if (argc != 5) {
        return 2;
    }
    if (GetEnvironmentVariableW(L"GLC_TEST_PRIVATE_CONSOLE", NULL, 0)) {
        return observe(argv[1], argv[2], argv[3], argv[4]);
    }

    if (!SetEnvironmentVariableW(L"GLC_TEST_PRIVATE_CONSOLE", L"1")) {
        return 2;
    }
    STARTUPINFOW setup = {.cb = sizeof setup,
                          .dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES,
                          .wShowWindow = SW_HIDE,
                          .hStdInput = GetStdHandle(STD_INPUT_HANDLE),
                          .hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE),
                          .hStdError = GetStdHandle(STD_ERROR_HANDLE)};
    wchar_t *cmd = _wcsdup(GetCommandLineW());
    if (!cmd) {
        return 2;
    }
    HANDLE child = start(argv[0], cmd, &setup, CREATE_NEW_CONSOLE);
    free(cmd);
    int status = finish(child, 30000);
    if (status) {
        fprintf(stderr, "Windows console test exited with %d\n", status);
    }
    return status;
}
