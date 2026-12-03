#ifndef GLC_H
#define GLC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A foreground call publishes one byte result. Cloth copies it before
   starting another call. The progress worker never accesses this storage. */
size_t glc_size(void);
uint64_t glc_word(size_t offset);
bool glc_arguments(void);
int32_t glc_git(const unsigned char *arguments, size_t length);

bool glc_is_directory(const unsigned char *path, size_t length);
bool glc_temp_checkout(void);
bool glc_remove_checkout(void);
bool glc_scan_root(const unsigned char *path, size_t length, bool confined);
uintptr_t glc_open(const unsigned char *name, size_t length);
int32_t glc_read(uintptr_t file);
uint64_t glc_file_word(size_t offset);
void glc_close(uintptr_t file);

void glc_filename_repr(const unsigned char *name, size_t length);
void glc_stdout(const unsigned char *text, size_t length);
void glc_stderr(const unsigned char *text, size_t length);
void glc_path_error(const unsigned char *text, size_t length);
void glc_percent(int64_t count, int64_t total);
int32_t glc_category(int32_t character);
size_t glc_help_columns(void);

void glc_progress_start(void);
void glc_progress(const unsigned char *message, size_t length, int64_t done, int64_t total);
void glc_progress_stop(void);

#endif
