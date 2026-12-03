#define _XOPEN_SOURCE 700
#define _CRT_RAND_S
#include "internal.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

static const char outside[] = "path does not resolve inside the checkout";

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <wchar.h>

static wchar_t *scan_dir, *boundary, *temporary;

static wchar_t *join(const wchar_t *base, const wchar_t *part) {
    size_t a = wcslen(base), b = wcslen(part);
    wchar_t *s = calloc(a + b + 2, sizeof *s);
    if (!s) {
        return NULL;
    }
    wcscpy(s, base);
    if (a && base[a - 1] != '\\' && base[a - 1] != '/') {
        s[a++] = '\\';
    }
    wcscpy(s + a, part);
    for (wchar_t *p = s; *p; ++p) {
        if (*p == '/') {
            *p = '\\';
        }
    }
    return s;
}

static wchar_t *absolute(const wchar_t *s) {
    DWORD size = GetFullPathNameW(s, 0, NULL, NULL);
    if (!size) {
        return NULL;
    }
    wchar_t *p = calloc(size, sizeof *p);
    if (!p || !GetFullPathNameW(s, size, p, NULL)) {
        free(p);
        return NULL;
    }
    if (!wcsncmp(p, L"\\\\?\\", 4) || !wcsncmp(p, L"\\\\.\\", 4)) {
        return p;
    }
    bool unc = !wcsncmp(p, L"\\\\", 2);
    wchar_t *extended = join(unc ? L"\\\\?\\UNC\\" : L"\\\\?\\", p + (unc ? 2 : 0));
    free(p);
    return extended;
}

static wchar_t *native_path(const unsigned char *path, size_t n) {
    Buffer bytes = decode_path(path, n);
    wchar_t *p = wide((char *)bytes.data);
    clear_buffer(&bytes);
    return p;
}

static wchar_t *final_name(HANDLE h) {
    DWORD size = GetFinalPathNameByHandleW(h, NULL, 0, FILE_NAME_NORMALIZED);
    if (!size) {
        return NULL;
    }
    wchar_t *p = calloc((size_t)size + 1, sizeof *p);
    if (!p || !GetFinalPathNameByHandleW(h, p, size + 1, FILE_NAME_NORMALIZED)) {
        free(p);
        return NULL;
    }
    return p;
}

static HANDLE open_path(const wchar_t *p, DWORD access) {
    return CreateFileW(p, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
}

static void file_error(DWORD e) {
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND || e == ERROR_INVALID_NAME) {
        os_error(ENOENT);
    } else if (e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION) {
        os_error(EACCES);
    } else if (e == ERROR_CANT_RESOLVE_FILENAME) {
        message(outside);
    } else {
        windows_error(e);
    }
}

bool glc_is_directory(const unsigned char *path, size_t n) {
    wchar_t *p = native_path(path, n), *full = p ? absolute(p) : NULL;
    DWORD attr = full ? GetFileAttributesW(full) : INVALID_FILE_ATTRIBUTES;
    free(p);
    free(full);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool glc_scan_root(const unsigned char *path, size_t n, bool confined) {
    wchar_t *p = native_path(path, n);
    free(scan_dir);
    free(boundary);
    boundary = NULL;
    scan_dir = p ? absolute(p) : NULL;
    free(p);
    if (!scan_dir) {
        windows_error(GetLastError());
        return false;
    }
    if (!confined) {
        return true;
    }
    HANDLE h = open_path(scan_dir, FILE_READ_ATTRIBUTES);
    if (h == INVALID_HANDLE_VALUE) {
        file_error(GetLastError());
        return false;
    }
    boundary = final_name(h);
    if (!boundary) {
        file_error(GetLastError());
    }
    CloseHandle(h);
    return boundary != NULL;
}

uintptr_t glc_open(const unsigned char *name, size_t n) {
    wchar_t *part = native_path(name, n), *p = part ? join(scan_dir, part) : NULL;
    free(part);
    if (!p) {
        os_error(EINVAL);
        return 0;
    }
    HANDLE h = open_path(p, GENERIC_READ);
    free(p);
    if (h == INVALID_HANDLE_VALUE) {
        file_error(GetLastError());
        return 0;
    }
    if (boundary) {
        wchar_t *target = final_name(h);
        if (!target) {
            file_error(GetLastError());
            CloseHandle(h);
            return 0;
        }
        size_t root_len = wcslen(boundary), len = wcslen(target);
        bool inside = len >= root_len && !wcsncmp(target, boundary, root_len) &&
                      (len == root_len || boundary[root_len - 1] == '\\' || target[root_len] == '\\');
        free(target);
        if (!inside) {
            CloseHandle(h);
            message(outside);
            return 0;
        }
    }
    BY_HANDLE_FILE_INFORMATION info;
    if (GetFileInformationByHandle(h, &info) && (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        CloseHandle(h);
        os_error(EACCES);
        return 0;
    }
    int fd = _open_osfhandle((intptr_t)h, _O_RDONLY | _O_BINARY);
    if (fd < 0) {
        os_error(errno);
        CloseHandle(h);
        return 0;
    }
    FILE *f = _fdopen(fd, "rb");
    if (!f) {
        os_error(errno);
        _close(fd);
    }
    return (uintptr_t)f;
}

static bool make_temp(const wchar_t *parent) {
    if (!parent || !*parent) {
        return false;
    }
    for (int i = 0; i < 32; ++i) {
        unsigned int a, b;
        if (rand_s(&a) || rand_s(&b)) {
            return false;
        }
        wchar_t name[32];
        swprintf(name, 32, L"glc-%08x%08x", a, b);
        wchar_t *path = join(parent, name), *full = path ? absolute(path) : NULL;
        free(path);
        if (!full) {
            return false;
        }
        if (CreateDirectoryW(full, NULL)) {
            temporary = full;
            return true;
        }
        DWORD error = GetLastError();
        free(full);
        if (error != ERROR_ALREADY_EXISTS) {
            return false;
        }
    }
    return false;
}

bool glc_temp_checkout(void) {
    wchar_t fallback[32768] = L"";
    GetTempPathW(32768, fallback);
    const wchar_t *dirs[] = {_wgetenv(L"TMPDIR"), _wgetenv(L"TEMP"), _wgetenv(L"TMP"), fallback, L"."};
    for (size_t i = 0; i < sizeof dirs / sizeof *dirs; ++i) {
        if (!make_temp(dirs[i])) {
            continue;
        }
        wchar_t *display = temporary;
        if (!wcsncmp(display, L"\\\\?\\UNC\\", 8)) {
            display += 6;
        } else if (!wcsncmp(display, L"\\\\?\\", 4)) {
            display += 4;
        }
        char *s = utf8(display);
        if (!s) {
            RemoveDirectoryW(temporary);
            free(temporary);
            temporary = NULL;
            os_error(EILSEQ);
            return false;
        }
        if (display == temporary + 6) {
            s[0] = '\\';
        }
        Buffer b = {0};
        encode_path(&b, (unsigned char *)s, strlen(s));
        publish(&b);
        free(s);
        return true;
    }
    message("No usable temporary directory found");
    return false;
}

/* Keep each ancestor open without write/delete sharing during traversal.
   OPEN_REPARSE_POINT addresses a link itself, including a directory junction. */
static bool remove_tree(const wchar_t *p) {
    HANDLE h =
        CreateFileW(p, DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, NULL,
                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
    }
    FILE_BASIC_INFO info;
    bool ok = GetFileInformationByHandleEx(h, FileBasicInfo, &info, sizeof info) != 0;
    if (ok && (info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
        !(info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        wchar_t *pattern = join(p, L"*");
        WIN32_FIND_DATAW item;
        if (!pattern) {
            CloseHandle(h);
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return false;
        }
        HANDLE search = FindFirstFileW(pattern, &item);
        DWORD error = GetLastError();
        free(pattern);
        ok = search != INVALID_HANDLE_VALUE || error == ERROR_FILE_NOT_FOUND;
        if (search != INVALID_HANDLE_VALUE) {
            do {
                if (!wcscmp(item.cFileName, L".") || !wcscmp(item.cFileName, L"..")) {
                    continue;
                }
                wchar_t *child = join(p, item.cFileName);
                ok = child && remove_tree(child);
                error = child ? GetLastError() : ERROR_NOT_ENOUGH_MEMORY;
                free(child);
                if (!ok) {
                    break;
                }
            } while (FindNextFileW(search, &item));
            if (ok) {
                error = GetLastError();
                ok = error == ERROR_NO_MORE_FILES;
            }
            FindClose(search);
        }
        if (!ok) {
            SetLastError(error);
        }
    }
    if (ok && (info.FileAttributes & FILE_ATTRIBUTE_READONLY)) {
        FILE_BASIC_INFO writable = {0};
        writable.FileAttributes = info.FileAttributes & ~FILE_ATTRIBUTE_READONLY;
        if (!writable.FileAttributes) {
            writable.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        }
        ok = SetFileInformationByHandle(h, FileBasicInfo, &writable, sizeof writable) != 0;
    }
    if (ok) {
        FILE_DISPOSITION_INFO disposition = {TRUE};
        ok = SetFileInformationByHandle(h, FileDispositionInfo, &disposition, sizeof disposition) != 0;
    }
    DWORD error = GetLastError();
    CloseHandle(h);
    if (!ok) {
        SetLastError(error);
    }
    return ok;
}

bool glc_remove_checkout(void) {
    if (!temporary) {
        return true;
    }
    bool ok = remove_tree(temporary);
    if (!ok) {
        windows_error(GetLastError());
    }
    free(temporary);
    temporary = NULL;
    return ok;
}

#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static char *scan_dir, *boundary, *temporary;
static int root_fd = -1;

static char *join(const char *a, const char *b) {
    size_t n = strlen(a), m = strlen(b);
    char *s = malloc(n + m + 2);
    if (s) {
        memcpy(s, a, n);
        if (n && a[n - 1] != '/') {
            s[n++] = '/';
        }
        memcpy(s + n, b, m + 1);
    }
    return s;
}

bool glc_is_directory(const unsigned char *path, size_t n) {
    Buffer b = decode_path(path, n);
    struct stat st;
    bool dir = stat((char *)b.data, &st) == 0 && S_ISDIR(st.st_mode);
    clear_buffer(&b);
    return dir;
}

bool glc_scan_root(const unsigned char *path, size_t n, bool confined) {
    Buffer b = decode_path(path, n);
    free(scan_dir);
    free(boundary);
    boundary = NULL;
    scan_dir = (char *)b.data;
    if (root_fd >= 0) {
        close(root_fd);
        root_fd = -1;
    }
    if (!confined) {
        return true;
    }
    boundary = realpath(scan_dir, NULL);
    if (boundary) {
        root_fd = open(boundary, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    }
    if (root_fd < 0) {
        os_error(errno);
        return false;
    }
    return true;
}

/* Resolve links, then open the canonical components relative to our root
   descriptor without following replacements between the check and open. */
static int confined_open(const char *path) {
    char *target = realpath(path, NULL);
    if (!target) {
        if (errno == ELOOP) {
            message(outside);
        } else {
            os_error(errno);
        }
        return -1;
    }
    size_t len = strlen(boundary);
    if (strncmp(boundary, target, len) || (len > 1 && target[len] && target[len] != '/')) {
        free(target);
        message(outside);
        return -1;
    }
    char *part = target + len;
    if (*part == '/') {
        ++part;
    }
    int fd = dup(root_fd);
    while (fd >= 0 && *part) {
        char *slash = strchr(part, '/');
        if (slash) {
            *slash = 0;
        }
        int child = openat(fd, part, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | (slash ? O_DIRECTORY : 0));
        int error = errno;
        close(fd);
        fd = child;
        errno = error;
        if (!slash) {
            break;
        }
        part = slash + 1;
    }
    if (fd < 0) {
        if (errno == ELOOP) {
            message(outside);
        } else {
            os_error(errno);
        }
    }
    free(target);
    return fd;
}

uintptr_t glc_open(const unsigned char *name, size_t n) {
    Buffer part = decode_path(name, n);
    char *p = join(scan_dir, (char *)part.data);
    clear_buffer(&part);
    if (!p) {
        os_error(ENOMEM);
        return 0;
    }
    int fd = boundary ? confined_open(p) : open(p, O_RDONLY | O_CLOEXEC);
    if (fd < 0 && !boundary) {
        os_error(errno);
    }
    free(p);
    if (fd < 0) {
        return 0;
    }
    struct stat st;
    if (fstat(fd, &st) == 0 && S_ISDIR(st.st_mode)) {
        close(fd);
        os_error(EISDIR);
        return 0;
    }
    FILE *f = fdopen(fd, "rb");
    if (!f) {
        os_error(errno);
        close(fd);
    }
    return (uintptr_t)f;
}

bool glc_temp_checkout(void) {
    const char *dirs[] = {
        getenv("TMPDIR"), getenv("TEMP"), getenv("TMP"), "/tmp", "/var/tmp", "/usr/tmp", "."};
    for (size_t i = 0; i < sizeof dirs / sizeof *dirs; ++i) {
        if (!dirs[i] || !*dirs[i]) {
            continue;
        }
        char *parent = realpath(dirs[i], NULL);
        if (!parent) {
            continue;
        }
        char *p = join(parent, "glc-XXXXXXXX");
        free(parent);
        if (!p) {
            os_error(ENOMEM);
            return false;
        }
        if (mkdtemp(p)) {
            temporary = p;
            Buffer b = {0};
            encode_path(&b, (unsigned char *)p, strlen(p));
            publish(&b);
            return true;
        }
        free(p);
    }
    message("No usable temporary directory found");
    return false;
}

static bool empty_dir(DIR *dir) {
    int fd = dirfd(dir);
    struct dirent *entry;
    for (;;) {
        errno = 0;
        entry = readdir(dir);
        if (!entry) {
            return errno == 0;
        }
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) {
            continue;
        }
        struct stat st;
        if (fstatat(fd, name, &st, AT_SYMLINK_NOFOLLOW) < 0) {
            return false;
        }
        if (!S_ISDIR(st.st_mode)) {
            if (unlinkat(fd, name, 0) < 0) {
                return false;
            }
            continue;
        }
        int child = openat(fd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (child < 0) {
            return false;
        }
        DIR *sub = fdopendir(child);
        if (!sub) {
            close(child);
            return false;
        }
        bool ok = empty_dir(sub);
        int e = errno;
        closedir(sub);
        if (!ok) {
            errno = e;
            return false;
        }
        if (unlinkat(fd, name, AT_REMOVEDIR) < 0) {
            return false;
        }
    }
}

bool glc_remove_checkout(void) {
    if (!temporary) {
        return true;
    }
    int fd = open(temporary, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    DIR *dir = fd >= 0 ? fdopendir(fd) : NULL;
    bool ok = dir && empty_dir(dir);
    int error = errno;
    if (dir) {
        closedir(dir);
    } else if (fd >= 0) {
        close(fd);
    }
    if (ok && rmdir(temporary) < 0) {
        error = errno;
        ok = false;
    }
    if (!ok) {
        os_error(error);
    }
    free(temporary);
    temporary = NULL;
    return ok;
}
#endif

static unsigned char block[65536];
static size_t block_size;

int32_t glc_read(uintptr_t handle) {
    FILE *f = (FILE *)handle;
    block_size = fread(block, 1, sizeof block, f);
    if (ferror(f)) {
        os_error(errno);
        return -1;
    }
    return (int32_t)block_size;
}
uint64_t glc_file_word(size_t at) {
    return at < block_size ? packed_word(block + at, block_size - at) : 0;
}
void glc_close(uintptr_t handle) {
    fclose((FILE *)handle);
}
