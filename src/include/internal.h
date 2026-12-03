#ifndef GLC_INTERNAL_H
#define GLC_INTERNAL_H

#include "glc.h"
#include <stdio.h>

typedef struct {
    unsigned char *data;
    size_t size;
    size_t capacity;
} Buffer;

void append(Buffer *b, const void *data, size_t length);
void clear_buffer(Buffer *b);
void publish(Buffer *b);
void message(const char *s);
void os_error(int error);
uint64_t packed_word(const unsigned char *data, size_t length);

/* Cloth strings contain Unicode scalars. The filename encoding round-trips
   undecodable POSIX bytes as well as literal characters in the escape range. */
void encode_path(Buffer *b, const unsigned char *s, size_t n);
Buffer decode_path(const unsigned char *s, size_t n);
void publish_utf8(const unsigned char *s, size_t n);

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
wchar_t *wide(const char *s);
char *utf8(const wchar_t *s);
void windows_error(DWORD code);
#endif
#endif
