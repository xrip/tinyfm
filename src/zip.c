#include "zip.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>
#endif

#define ZIP_EOCD_SIGNATURE 0x06054b50u
#define ZIP_CD_SIGNATURE 0x02014b50u

static uint16_t read_u16(const uint8_t *data)
{
    return (uint16_t)(data[0] | ((uint16_t)data[1] << 8));
}

static uint32_t read_u32(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) |
           ((uint32_t)data[3] << 24);
}

#ifdef _WIN32
static FILE *fopen_utf8(const char *path, const char *mode)
{
    wchar_t wide_path[4096];
    wchar_t wide_mode[16];
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wide_path,
                            (int)(sizeof(wide_path) / sizeof(wide_path[0]))) <= 0 ||
        MultiByteToWideChar(CP_UTF8, 0, mode, -1, wide_mode,
                            (int)(sizeof(wide_mode) / sizeof(wide_mode[0]))) <= 0) {
        return NULL;
    }
    return _wfopen(wide_path, wide_mode);
}
#else
static FILE *fopen_utf8(const char *path, const char *mode)
{
    return fopen(path, mode);
}
#endif

static time_t dos_date_time_to_time_t(uint16_t dos_date, uint16_t dos_time)
{
    if (dos_date == 0) {
        return 0;
    }

    struct tm local_time = {0};
    local_time.tm_year = ((dos_date >> 9) & 0x7f) + 80;
    local_time.tm_mon = ((dos_date >> 5) & 0x0f) - 1;
    local_time.tm_mday = dos_date & 0x1f;
    local_time.tm_hour = (dos_time >> 11) & 0x1f;
    local_time.tm_min = (dos_time >> 5) & 0x3f;
    local_time.tm_sec = (dos_time & 0x1f) * 2;
    local_time.tm_isdst = -1;
    return mktime(&local_time);
}

static bool read_eocd(FILE *file, uint32_t *cd_offset, uint32_t *cd_size)
{
    if (fseek(file, 0, SEEK_END) != 0) {
        return false;
    }

    long file_size = ftell(file);
    if (file_size < 22) {
        return false;
    }

    long search_start = file_size > 22 + 65535 ? file_size - (22 + 65535) : 0;
    size_t search_size = (size_t)(file_size - search_start);
    uint8_t *buffer = malloc(search_size);
    if (buffer == NULL) {
        return false;
    }

    if (fseek(file, search_start, SEEK_SET) != 0 ||
        fread(buffer, 1, search_size, file) != search_size) {
        free(buffer);
        return false;
    }

    bool found = false;
    for (size_t index = search_size - 22;; --index) {
        if (read_u32(buffer + index) == ZIP_EOCD_SIGNATURE) {
            *cd_size = read_u32(buffer + index + 12);
            *cd_offset = read_u32(buffer + index + 16);
            found = true;
            break;
        }
        if (index == 0) {
            break;
        }
    }

    free(buffer);
    return found;
}

void zip_close(ZipArchive *zip)
{
    free(zip->central_directory);
    memset(zip, 0, sizeof(*zip));
}

bool zip_open(ZipArchive *zip, const char *path)
{
    memset(zip, 0, sizeof(*zip));

    FILE *file = fopen_utf8(path, "rb");
    if (file == NULL) {
        return false;
    }

    uint32_t cd_offset = 0;
    uint32_t cd_size = 0;
    if (!read_eocd(file, &cd_offset, &cd_size) || cd_size == 0) {
        fclose(file);
        errno = EINVAL;
        return false;
    }

    uint8_t *central_directory = malloc(cd_size);
    if (central_directory == NULL) {
        fclose(file);
        return false;
    }

    if (fseek(file, (long)cd_offset, SEEK_SET) != 0 ||
        fread(central_directory, 1, cd_size, file) != cd_size) {
        free(central_directory);
        fclose(file);
        return false;
    }
    fclose(file);

    zip->central_directory = central_directory;
    zip->central_directory_size = cd_size;
    return true;
}

void zip_listing_free(ZipListing *listing)
{
    if (listing == NULL) {
        return;
    }
    for (size_t index = 0; index < listing->count; ++index) {
        free(listing->entries[index].name);
    }
    free(listing->entries);
    memset(listing, 0, sizeof(*listing));
}

static bool listing_has_name(const ZipListing *listing, const char *name, bool is_directory)
{
    for (size_t index = 0; index < listing->count; ++index) {
        if (listing->entries[index].is_directory == is_directory &&
            strcmp(listing->entries[index].name, name) == 0) {
            return true;
        }
    }
    return false;
}

static bool listing_add(ZipListing *listing,
                        const char *name,
                        bool is_directory,
                        uint32_t size,
                        time_t modified_at)
{
    if (listing_has_name(listing, name, is_directory)) {
        return true;
    }

    ZipEntry *entries =
        realloc(listing->entries, (listing->count + 1u) * sizeof(*entries));
    if (entries == NULL) {
        return false;
    }
    listing->entries = entries;

    ZipEntry *entry = &listing->entries[listing->count];
    size_t name_length = strlen(name);
    entry->name = malloc(name_length + 1u);
    if (entry->name == NULL) {
        return false;
    }
    memcpy(entry->name, name, name_length + 1u);
    entry->is_directory = is_directory;
    entry->size = size;
    entry->modified_at = modified_at;
    ++listing->count;
    return true;
}

bool zip_list_directory(const ZipArchive *zip, const char *prefix, ZipListing *listing)
{
    memset(listing, 0, sizeof(*listing));
    if (prefix == NULL) {
        prefix = "";
    }

    size_t prefix_length = strlen(prefix);
    const uint8_t *cursor = zip->central_directory;
    const uint8_t *end = cursor + zip->central_directory_size;

    while (cursor + 46 <= end) {
        if (read_u32(cursor) != ZIP_CD_SIGNATURE) {
            zip_listing_free(listing);
            errno = EINVAL;
            return false;
        }

        uint16_t dos_time = read_u16(cursor + 12);
        uint16_t dos_date = read_u16(cursor + 14);
        uint32_t uncompressed_size = read_u32(cursor + 24);
        uint16_t name_length = read_u16(cursor + 28);
        uint16_t extra_length = read_u16(cursor + 30);
        uint16_t comment_length = read_u16(cursor + 32);
        const uint8_t *name_bytes = cursor + 46;
        if (name_bytes + name_length > end) {
            zip_listing_free(listing);
            errno = EINVAL;
            return false;
        }

        char *full_name = malloc((size_t)name_length + 1u);
        if (full_name == NULL) {
            zip_listing_free(listing);
            return false;
        }
        memcpy(full_name, name_bytes, name_length);
        full_name[name_length] = '\0';
        for (uint16_t i = 0; i < name_length; ++i) {
            if (full_name[i] == '\\') {
                full_name[i] = '/';
            }
        }

        cursor = name_bytes + name_length + extra_length + comment_length;

        if (prefix_length > 0 && strncmp(full_name, prefix, prefix_length) != 0) {
            free(full_name);
            continue;
        }

        const char *rest = full_name + prefix_length;
        if (rest[0] == '\0') {
            free(full_name);
            continue;
        }

        const char *slash = strchr(rest, '/');
        time_t modified_at = dos_date_time_to_time_t(dos_date, dos_time);
        bool ok;
        if (slash != NULL) {
            size_t folder_length = (size_t)(slash - rest);
            if (folder_length == 0 || folder_length >= 256) {
                free(full_name);
                continue;
            }

            char folder_name[256];
            memcpy(folder_name, rest, folder_length);
            folder_name[folder_length] = '\0';
            ok = listing_add(listing, folder_name, true, 0, modified_at);
        } else {
            ok = listing_add(listing, rest, false, uncompressed_size, modified_at);
        }

        free(full_name);
        if (!ok) {
            zip_listing_free(listing);
            return false;
        }
    }

    return true;
}
