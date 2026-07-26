#include "zip.h"
#include "scratch.h"

#include <errno.h>
#if !TINYFM_EMBEDDED_PROFILE
#include <stdlib.h>
#endif
#include <string.h>

#define ZIP_EOCD_SIGNATURE 0x06054b50u
#define ZIP_CD_SIGNATURE 0x02014b50u
#if TINYFM_EMBEDDED_PROFILE
#define ZIP_MAX_ENTRIES 64u
#define ZIP_MAX_CD_BYTES (4u * 1024u)
#endif
#define ZIP_EOCD_CHUNK 8192u

static uint16_t read_u16(const uint8_t *data)
{
    return (uint16_t)(data[0] | ((uint16_t)data[1] << 8));
}

static uint32_t read_u32(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) |
           ((uint32_t)data[3] << 24);
}

#if !TINYFM_EMBEDDED_PROFILE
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
#endif

static bool read_eocd(const ZipReader *reader,
                      uint32_t *cd_offset,
                      uint32_t *cd_size,
                      Scratch *scratch)
{
    if (reader->size < 22u) {
        return false;
    }

    uint32_t search_start = reader->size > 22u + 65535u
                          ? reader->size - (22u + 65535u)
                          : 0u;
    ScratchMark mark = scratch_mark(scratch);
    uint8_t *buffer = scratch_alloc(scratch, ZIP_EOCD_CHUNK);
    if (buffer == NULL) {
        scratch_rewind(scratch, mark);
        return false;
    }

    bool found = false;
    uint32_t position = reader->size;
    while (position > search_start && !found) {
        uint32_t chunk_start = position > ZIP_EOCD_CHUNK
                             ? position - ZIP_EOCD_CHUNK
                             : search_start;
        if (chunk_start < search_start) {
            chunk_start = search_start;
        }
        size_t chunk_size = (size_t)(position - chunk_start);
        if (chunk_size < 22) {
            break;
        }

        if (!reader->read_at(reader->context, chunk_start, buffer, chunk_size)) {
            scratch_rewind(scratch, mark);
            return false;
        }

        for (size_t index = chunk_size - 22;; --index) {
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

        /* Overlap so a signature spanning chunks is not missed. */
        position = chunk_start + 21;
        if (position <= search_start) {
            break;
        }
    }

    scratch_rewind(scratch, mark);
    return found;
}

void zip_close(ZipArchive *zip)
{
#if !TINYFM_EMBEDDED_PROFILE
    free(zip->central_directory);
#endif
    memset(zip, 0, sizeof(*zip));
}

bool zip_open(ZipArchive *zip, const ZipReader *reader, Scratch *scratch)
{
    memset(zip, 0, sizeof(*zip));
    if (reader == NULL || reader->read_at == NULL) {
        errno = EINVAL;
        return false;
    }

    uint32_t cd_offset = 0;
    uint32_t cd_size = 0;
    if (!read_eocd(reader, &cd_offset, &cd_size, scratch) ||
        cd_size == 0 ||
#if TINYFM_EMBEDDED_PROFILE
        cd_size > ZIP_MAX_CD_BYTES ||
#endif
        cd_offset > reader->size || cd_size > reader->size - cd_offset) {
#if TINYFM_EMBEDDED_PROFILE
        errno = cd_size > ZIP_MAX_CD_BYTES ? EFBIG : EINVAL;
#else
        errno = EINVAL;
#endif
        return false;
    }

#if TINYFM_EMBEDDED_PROFILE
    uint8_t *central_directory = scratch_alloc(scratch, cd_size);
#else
    uint8_t *central_directory = malloc(cd_size);
#endif
    if (central_directory == NULL) {
        return false;
    }

    if (!reader->read_at(reader->context,
                         cd_offset,
                         central_directory,
                         cd_size)) {
#if !TINYFM_EMBEDDED_PROFILE
        free(central_directory);
#endif
        return false;
    }

    zip->central_directory = central_directory;
    zip->central_directory_size = cd_size;
    return true;
}

void zip_listing_free(ZipListing *listing)
{
    if (listing == NULL) {
        return;
    }
#if !TINYFM_EMBEDDED_PROFILE
    for (size_t index = 0; index < listing->count; ++index) {
        free(listing->entries[index].name);
    }
    free(listing->entries);
#endif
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
#if !TINYFM_EMBEDDED_PROFILE
                        time_t modified_at,
#endif
                        Scratch *scratch)
{
    if (listing_has_name(listing, name, is_directory)) {
        return true;
    }
#if TINYFM_EMBEDDED_PROFILE
    if (listing->count >= listing->capacity) {
        return true;
    }
    ZipEntry *entry = &listing->entries[listing->count];
#else
    (void)scratch;
    ZipEntry *entries = realloc(listing->entries,
                                (listing->count + 1u) * sizeof(*entries));
    if (entries == NULL) {
        return false;
    }
    listing->entries = entries;
    ZipEntry *entry = &entries[listing->count];
#endif
    size_t name_length = strlen(name);
#if TINYFM_EMBEDDED_PROFILE
    entry->name = scratch_alloc(scratch, name_length + 1u);
#else
    entry->name = malloc(name_length + 1u);
#endif
    if (entry->name == NULL) {
        return false;
    }
    memcpy(entry->name, name, name_length + 1u);
    entry->is_directory = is_directory;
    entry->size = size;
#if !TINYFM_EMBEDDED_PROFILE
    entry->modified_at = modified_at;
#endif
    ++listing->count;
    return true;
}

bool zip_list_directory(const ZipArchive *zip,
                        const char *prefix,
                        ZipListing *listing,
                        Scratch *scratch)
{
    memset(listing, 0, sizeof(*listing));
#if TINYFM_EMBEDDED_PROFILE
    listing->entries = scratch_alloc(scratch, ZIP_MAX_ENTRIES * sizeof(*listing->entries));
    if (listing->entries == NULL) {
        return false;
    }
    listing->capacity = ZIP_MAX_ENTRIES;
#else
    (void)scratch;
#endif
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

#if !TINYFM_EMBEDDED_PROFILE
        uint16_t dos_time = read_u16(cursor + 12);
        uint16_t dos_date = read_u16(cursor + 14);
#endif
        uint32_t uncompressed_size = read_u32(cursor + 24);
        uint16_t name_length = read_u16(cursor + 28);
        uint16_t extra_length = read_u16(cursor + 30);
        uint16_t comment_length = read_u16(cursor + 32);
        const uint8_t *name_bytes = cursor + 46;
        size_t record_bytes = (size_t)name_length +
                              (size_t)extra_length +
                              (size_t)comment_length;
        if (record_bytes > (size_t)(end - name_bytes)) {
            zip_listing_free(listing);
            errno = EINVAL;
            return false;
        }

#if TINYFM_EMBEDDED_PROFILE
        char name_storage[256];
        if (name_length >= sizeof(name_storage)) {
            cursor = name_bytes + record_bytes;
            continue;
        }
        char *full_name = name_storage;
#else
        char *full_name = malloc((size_t)name_length + 1u);
        if (full_name == NULL) {
            zip_listing_free(listing);
            return false;
        }
#endif
        memcpy(full_name, name_bytes, name_length);
        full_name[name_length] = '\0';
        for (uint16_t i = 0; i < name_length; ++i) {
            if (full_name[i] == '\\') {
                full_name[i] = '/';
            }
        }

        cursor = name_bytes + record_bytes;

        bool ok = true;
        if ((prefix_length == 0 || strncmp(full_name, prefix, prefix_length) == 0) &&
            full_name[prefix_length] != '\0') {
            char *rest = full_name + prefix_length;
            char *slash = strchr(rest, '/');
#if !TINYFM_EMBEDDED_PROFILE
            time_t modified_at = dos_date_time_to_time_t(dos_date, dos_time);
#endif
            if (slash != NULL) {
                size_t folder_length = (size_t)(slash - rest);
                if (folder_length > 0) {
                    *slash = '\0';
                    ok = listing_add(listing,
                                     rest,
                                     true,
                                     0,
#if !TINYFM_EMBEDDED_PROFILE
                                     modified_at,
#endif
                                     scratch);
                }
            } else {
                ok = listing_add(listing,
                                 rest,
                                 false,
                                 uncompressed_size,
#if !TINYFM_EMBEDDED_PROFILE
                                 modified_at,
#endif
                                 scratch);
            }
        }

#if !TINYFM_EMBEDDED_PROFILE
        free(full_name);
#endif
        if (!ok) {
            zip_listing_free(listing);
            return false;
        }
    }

    return true;
}
