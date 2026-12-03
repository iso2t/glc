#include "internal.h"
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <limits.h>
#include <shellapi.h>
#elif defined(__APPLE__)
#include <crt_externs.h>
#endif

/* Public utf8proc functions from Cloth's bundled runtime archive. */
extern ptrdiff_t utf8proc_iterate(const unsigned char *, ptrdiff_t, int32_t *);
extern ptrdiff_t utf8proc_encode_char(int32_t, unsigned char *);
extern const char *utf8proc_category_string(int32_t);

static Buffer result;
enum { BYTE_BASE = 0xf0000, ESCAPE = 0xf0100 };

void append(Buffer *b, const void *data, size_t length) {
    if (length > SIZE_MAX - b->size - 1) {
        abort();
    }
    size_t needed = b->size + length + 1;
    if (needed > b->capacity) {
        size_t cap = b->capacity < 128 ? 128 : b->capacity;
        while (cap < needed) {
            cap = cap > SIZE_MAX / 2 ? needed : cap * 2;
        }
        unsigned char *p = realloc(b->data, cap);
        if (!p) {
            fputs("GLC: out of memory\n", stderr);
            exit(1);
        }
        b->data = p;
        b->capacity = cap;
    }
    if (length) {
        memcpy(b->data + b->size, data, length);
    }
    b->size += length;
    b->data[b->size] = 0;
}

void clear_buffer(Buffer *b) {
    free(b->data);
    *b = (Buffer){0};
}
void publish(Buffer *b) {
    clear_buffer(&result);
    result = *b;
    *b = (Buffer){0};
}
void message(const char *s) {
    result.size = 0;
    append(&result, s, strlen(s));
}
void os_error(int error) {
    message(strerror(error));
}
size_t glc_size(void) {
    return result.size;
}

uint64_t packed_word(const unsigned char *data, size_t length) {
    uint64_t word = 0;
    for (size_t i = 0; i < length && i < 8; ++i) {
        word |= (uint64_t)data[i] << (8 * i);
    }
    return word;
}
uint64_t glc_word(size_t at) {
    return at < result.size ? packed_word(result.data + at, result.size - at) : 0;
}

static void scalar(Buffer *b, int32_t c) {
    unsigned char bytes[4];
    size_t n = (size_t)utf8proc_encode_char(c, bytes);
    append(b, bytes, n);
}

static ptrdiff_t next(const unsigned char *s, size_t n, int32_t *c) {
    return utf8proc_iterate(s, (ptrdiff_t)(n < 4 ? n : 4), c);
}

void encode_path(Buffer *b, const unsigned char *s, size_t n) {
    for (size_t i = 0; i < n;) {
        int32_t c;
        ptrdiff_t width = next(s + i, n - i, &c);
        if (width < 1) {
            scalar(b, BYTE_BASE + s[i++]);
            continue;
        }
        if ((c >= BYTE_BASE + 128 && c <= BYTE_BASE + 255) || c == ESCAPE) {
            scalar(b, ESCAPE);
        }
        append(b, s + i, (size_t)width);
        i += (size_t)width;
    }
}

Buffer decode_path(const unsigned char *s, size_t n) {
    Buffer b = {0};
    append(&b, NULL, 0);
    bool escaped = false;
    for (size_t i = 0; i < n;) {
        int32_t c;
        ptrdiff_t width = next(s + i, n - i, &c);
        if (width < 1) {
            append(&b, s + i++, 1);
            continue;
        }
        if (!escaped && c == ESCAPE) {
            escaped = true;
            i += (size_t)width;
            continue;
        }
        if (!escaped && c >= BYTE_BASE + 128 && c <= BYTE_BASE + 255) {
            unsigned char raw = (unsigned char)(c - BYTE_BASE);
            append(&b, &raw, 1);
        } else {
            append(&b, s + i, (size_t)width);
        }
        i += (size_t)width;
        escaped = false;
    }
    return b;
}

/* Match the replacement of each maximal ill-formed UTF-8 subsequence. */
void publish_utf8(const unsigned char *s, size_t n) {
    Buffer b = {0};
    for (size_t i = 0; i < n;) {
        int32_t c;
        ptrdiff_t width = next(s + i, n - i, &c);
        if (width > 0) {
            append(&b, s + i, (size_t)width);
            i += (size_t)width;
            continue;
        }
        unsigned char lead = s[i++];
        size_t tails = lead >= 0xc2 && lead <= 0xdf   ? 1
                       : lead >= 0xe0 && lead <= 0xef ? 2
                       : lead >= 0xf0 && lead <= 0xf4 ? 3
                                                      : 0;
        if (i < n && ((lead == 0xe0 && s[i] < 0xa0) || (lead == 0xed && s[i] >= 0xa0) ||
                      (lead == 0xf0 && s[i] < 0x90) || (lead == 0xf4 && s[i] >= 0x90))) {
            tails = 0;
        }
        while (tails && i < n && (s[i] & 0xc0) == 0x80) {
            --tails;
            ++i;
        }
        scalar(&b, 0xfffd);
    }
    publish(&b);
}

int32_t glc_category(int32_t c) {
    const char *cat = utf8proc_category_string(c);
    return (unsigned char)cat[0] * 256 + (unsigned char)cat[1];
}

void glc_filename_repr(const unsigned char *name, size_t length) {
    Buffer raw = decode_path(name, length), out = {0};
    char quote = memchr(raw.data, '\'', raw.size) && !memchr(raw.data, '"', raw.size) ? '"' : '\'';
    append(&out, &quote, 1);
    for (size_t i = 0; i < raw.size;) {
        int32_t c;
        ptrdiff_t width = next(raw.data + i, raw.size - i, &c);
        if (width < 1) {
            c = 0xdc00 + raw.data[i];
            width = 1;
        }
        char category = utf8proc_category_string(c)[0];
        if (c == quote || c == '\\') {
            append(&out, "\\", 1);
            append(&out, raw.data + i, 1);
        } else if (c == '\n' || c == '\r' || c == '\t') {
            append(&out, c == '\n' ? "\\n" : c == '\r' ? "\\r" : "\\t", 2);
        } else if (c != ' ' && (category == 'C' || category == 'Z')) {
            char escaped[12];
            snprintf(escaped, sizeof escaped,
                     c < 256       ? "\\x%02x"
                     : c <= 0xffff ? "\\u%04x"
                                   : "\\U%08x",
                     (unsigned)c);
            append(&out, escaped, strlen(escaped));
        } else {
            append(&out, raw.data + i, (size_t)width);
        }
        i += (size_t)width;
    }
    append(&out, &quote, 1);
    clear_buffer(&raw);
    publish(&out);
}

static void write_text(FILE *stream, const unsigned char *s, size_t n) {
#ifdef _WIN32
    HANDLE handle = GetStdHandle(stream == stdout ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
    DWORD mode;
    if (n && n <= INT_MAX && GetConsoleMode(handle, &mode)) {
        // Console output should be readable under any active Windows code page.
        int units = MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)n, NULL, 0);
        wchar_t *text = units ? calloc((size_t)units * 2, sizeof *text) : NULL;
        if (text && MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)n, text, units)) {
            size_t end = (size_t)units;
            for (int i = 0; i < units; ++i) {
                if (text[i] == L'\n') {
                    ++end;
                }
            }
            size_t at = end;
            for (int i = units; i > 0; --i) {
                wchar_t c = text[i - 1];
                text[--at] = c;
                if (c == L'\n') {
                    text[--at] = L'\r';
                }
            }
            fflush(stream);
            while (at < end) {
                DWORD written;
                DWORD chunk = (DWORD)(end - at > 16384 ? 16384 : end - at);
                if (!WriteConsoleW(handle, text + at, chunk, &written, NULL) || !written) {
                    break;
                }
                at += written;
            }
            free(text);
            return;
        }
        free(text);
    }
#endif
    fwrite(s, 1, n, stream);
    fflush(stream);
}

void glc_stdout(const unsigned char *s, size_t n) {
    Buffer raw = decode_path(s, n);
    write_text(stdout, raw.data, raw.size);
    clear_buffer(&raw);
}

void glc_stderr(const unsigned char *s, size_t n) {
    write_text(stderr, s, n);
}

void glc_path_error(const unsigned char *s, size_t n) {
    Buffer raw = decode_path(s, n);
    Buffer out = {0};
    for (size_t i = 0; i < raw.size;) {
        int32_t c;
        ptrdiff_t width = next(raw.data + i, raw.size - i, &c);
        if (width < 1) {
            char escaped[8];
            snprintf(escaped, sizeof escaped, "\\udc%02x", (unsigned)raw.data[i++]);
            append(&out, escaped, 6);
        } else {
            append(&out, raw.data + i, (size_t)width);
            i += (size_t)width;
        }
    }
    append(&out, "\n", 1);
    write_text(stderr, out.data, out.size);
    clear_buffer(&out);
    clear_buffer(&raw);
}

void glc_percent(int64_t count, int64_t total) {
    char text[32];
    snprintf(text, sizeof text, "%.1f%%", total ? (double)count / (double)total * 100.0 : 0.0);
    message(text);
}

#ifdef _WIN32
wchar_t *wide(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    if (!n) {
        return NULL;
    }
    wchar_t *w = calloc((size_t)n, sizeof *w);
    if (w && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n)) {
        free(w);
        return NULL;
    }
    return w;
}
char *utf8(const wchar_t *s) {
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s, -1, NULL, 0, NULL, NULL);
    if (!n) {
        return NULL;
    }
    char *p = malloc((size_t)n);
    if (p && !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s, -1, p, n, NULL, NULL)) {
        free(p);
        return NULL;
    }
    return p;
}
void windows_error(DWORD code) {
    wchar_t *description = NULL;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                       FORMAT_MESSAGE_IGNORE_INSERTS,
                   NULL, code, 0, (wchar_t *)&description, 0, NULL);
    char *text = description ? utf8(description) : NULL;
    char prefix[48];
    snprintf(prefix, sizeof prefix, "[WinError %lu] ", (unsigned long)code);
    message(prefix);
    const char *detail = text ? text : "Windows error";
    size_t length = strcspn(detail, "\r\n");
    while (length && (detail[length - 1] == '.' || detail[length - 1] == ' ')) {
        --length;
    }
    append(&result, detail, length);
    free(text);
    LocalFree(description);
}
#endif

#if defined(__linux__) && defined(__GLIBC__)
/* glibc supplies the original argc/argv to ELF initialization functions,
   including when the executable runs in a chroot without procfs. */
static int startup_count;
static char **startup_args;
__attribute__((constructor)) static void remember_args(int argc, char **argv, char **env) {
    (void)env;
    startup_count = argc;
    startup_args = argv;
}
#endif

bool glc_arguments(void) {
    Buffer args = {0};
#ifdef _WIN32
    int count = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!argv) {
        windows_error(GetLastError());
        return false;
    }
    for (int i = 1; i < count; ++i) {
        char *s = utf8(argv[i]);
        if (!s) {
            LocalFree(argv);
            clear_buffer(&args);
            os_error(EILSEQ);
            return false;
        }
        encode_path(&args, (const unsigned char *)s, strlen(s) + 1);
        free(s);
    }
    LocalFree(argv);
#elif defined(__APPLE__)
    char **argv = *_NSGetArgv();
    for (int i = 1; i < *_NSGetArgc(); ++i) {
        encode_path(&args, (unsigned char *)argv[i], strlen(argv[i]) + 1);
    }
#elif defined(__linux__) && defined(__GLIBC__)
    for (int i = 1; i < startup_count; ++i) {
        encode_path(&args, (unsigned char *)startup_args[i], strlen(startup_args[i]) + 1);
    }
#else
    /* Reading the native argument bytes preserves POSIX surrogate-escaped
       paths that cannot enter a Cloth main(string[]) as Unicode strings. */
    FILE *f = fopen("/proc/self/cmdline", "rb");
    if (!f) {
        os_error(errno);
        return false;
    }
    Buffer raw = {0};
    unsigned char chunk[4096];
    size_t n;
    while ((n = fread(chunk, 1, sizeof chunk, f)) != 0) {
        append(&raw, chunk, n);
    }
    if (ferror(f)) {
        os_error(errno);
        clear_buffer(&raw);
        fclose(f);
        return false;
    }
    fclose(f);
    if (raw.size) {
        unsigned char *first = memchr(raw.data, 0, raw.size);
        if (first) {
            encode_path(&args, first + 1, raw.size - (size_t)(first + 1 - raw.data));
        }
    }
    clear_buffer(&raw);
#endif
    publish(&args);
    return true;
}
