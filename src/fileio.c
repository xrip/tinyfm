#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "fileio.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>
#else
#include <unistd.h>
#endif

bool path_is_root(const char *path)
{
#ifdef _WIN32
    return strlen(path) == 3 && isalpha((unsigned char)path[0]) && path[1] == ':' &&
           (path[2] == '\\' || path[2] == '/');
#else
    return strcmp(path, "/") == 0;
#endif
}

char path_separator(void)
{
#ifdef _WIN32
    return '\\';
#else
    return '/';
#endif
}

/* Adds one name to a path already in the buffer. A tree walk can push and cut
 * back the same buffer instead of carrying a fresh path down every level. */
bool path_push(char *path, size_t capacity, const char *name)
{
    size_t length = strlen(path);
    size_t left = capacity - length;
    bool has_separator = length > 0 &&
                         (path[length - 1] == '/' || path[length - 1] == '\\');

    int written = has_separator
                ? snprintf(path + length, left, "%s", name)
                : snprintf(path + length, left, "%c%s", path_separator(), name);
    return written >= 0 && (size_t)written < left;
}

bool path_join(char *output, size_t capacity, const char *directory, const char *name)
{
    int written = snprintf(output, capacity, "%s", directory);
    return written >= 0 && (size_t)written < capacity &&
           path_push(output, capacity, name);
}

#ifdef _WIN32
/* FILETIME helpers stay in main.c; only path conversion is shared. */

bool utf8_to_wide(const char *utf8, wchar_t *wide, size_t capacity)
{
    return capacity > 0 &&
           MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wide, (int)capacity) > 0;
}

bool wide_to_utf8(const wchar_t *wide, char *utf8, size_t capacity)
{
    return capacity > 0 &&
           WideCharToMultiByte(CP_UTF8, 0, wide, -1, utf8, (int)capacity, NULL, NULL) > 0;
}

FILE *fopen_utf8(const char *path, const char *mode)
{
    wchar_t wide_path[PATH_MAX];
    wchar_t wide_mode[16];
    if (!utf8_to_wide(path, wide_path, PATH_MAX) ||
        !utf8_to_wide(mode, wide_mode, sizeof(wide_mode) / sizeof(wide_mode[0]))) {
        return NULL;
    }
    return _wfopen(wide_path, wide_mode);
}

/* Plain stat() reads the path in the ANSI code page, so it cannot see a name
 * with letters outside it. Every path here is UTF-8, so go through the wide
 * call instead. */
static bool stat_utf8(const char *path, struct _stat64 *metadata)
{
    wchar_t wide_path[PATH_MAX];
    if (!utf8_to_wide(path, wide_path, PATH_MAX)) {
        errno = ENOENT;
        return false;
    }
    return _wstat64(wide_path, metadata) == 0;
}
#else
FILE *fopen_utf8(const char *path, const char *mode)
{
    return fopen(path, mode);
}
#endif


const char *path_base_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    const char *last = slash;
    if (backslash != NULL && (last == NULL || backslash > last)) {
        last = backslash;
    }
    return last == NULL ? path : last + 1;
}

bool path_exists(const char *path)
{
#ifdef _WIN32
    struct _stat64 metadata;
    return stat_utf8(path, &metadata);
#else
    struct stat metadata;
    return stat(path, &metadata) == 0;
#endif
}


bool file_seek(FILE *file, uint64_t offset)
{
#ifdef _WIN32
    return _fseeki64(file, (__int64)offset, SEEK_SET) == 0;
#else
    return fseeko(file, (off_t)offset, SEEK_SET) == 0;
#endif
}

bool file_size_of(const char *path, uint64_t *size_out)
{
#ifdef _WIN32
    struct _stat64 metadata;
    if (!stat_utf8(path, &metadata)) {
        return false;
    }
#else
    struct stat metadata;
    if (stat(path, &metadata) != 0) {
        return false;
    }
#endif
    if (metadata.st_size < 0) {
        errno = EIO;
        return false;
    }
    *size_out = (uint64_t)metadata.st_size;
    return true;
}

bool file_replace(const char *source, const char *destination)
{
#ifdef _WIN32
    wchar_t wide_source[PATH_MAX];
    wchar_t wide_destination[PATH_MAX];
    if (!utf8_to_wide(source, wide_source, PATH_MAX) ||
        !utf8_to_wide(destination, wide_destination, PATH_MAX)) {
        return false;
    }
    if (MoveFileExW(wide_source, wide_destination, MOVEFILE_REPLACE_EXISTING) != 0) {
        return true;
    }
    errno = EIO;
    return false;
#else
    return rename(source, destination) == 0;
#endif
}

bool file_remove(const char *path)
{
#ifdef _WIN32
    wchar_t wide_path[PATH_MAX];
    if (!utf8_to_wide(path, wide_path, PATH_MAX)) {
        return false;
    }
    if (DeleteFileW(wide_path) != 0) {
        return true;
    }
    errno = EIO;
    return false;
#else
    return remove(path) == 0;
#endif
}

