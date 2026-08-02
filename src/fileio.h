#ifndef TINYFM_FILEIO_H
#define TINYFM_FILEIO_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "config.h"

#ifdef _WIN32
#include <stddef.h>
bool utf8_to_wide(const char *utf8, wchar_t *wide, size_t capacity);
bool wide_to_utf8(const wchar_t *wide, char *utf8, size_t capacity);
#endif

bool path_is_root(const char *path);
char path_separator(void);
bool path_push(char *path, size_t capacity, const char *name);
bool path_join(char *output, size_t capacity, const char *directory, const char *name);
const char *path_base_name(const char *path);
bool path_exists(const char *path);

FILE *fopen_utf8(const char *path, const char *mode);
bool file_seek(FILE *file, uint64_t offset);
bool file_size_of(const char *path, uint64_t *size_out);
bool file_replace(const char *source, const char *destination);
bool file_remove(const char *path);

#endif
