#ifndef TINYFM_ZIP_H
#define TINYFM_ZIP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef TINYFM_EMBEDDED_PROFILE
#define TINYFM_EMBEDDED_PROFILE 1
#endif

#if !TINYFM_EMBEDDED_PROFILE
#include <time.h>
#endif

#include "scratch.h"

typedef struct {
    char *name;
    bool is_directory;
    uint32_t size;
#if !TINYFM_EMBEDDED_PROFILE
    time_t modified_at;
#endif
} ZipEntry;

typedef struct {
    ZipEntry *entries;
    size_t count;
    size_t capacity;
} ZipListing;

typedef struct {
    uint8_t *central_directory;
    uint32_t central_directory_size;
} ZipArchive;

typedef bool (*ZipReadAt)(void *context,
                          uint32_t offset,
                          void *buffer,
                          size_t size);

typedef struct {
    void *context;
    uint32_t size;
    ZipReadAt read_at;
} ZipReader;

bool zip_open(ZipArchive *zip, const ZipReader *reader, Scratch *scratch);
void zip_close(ZipArchive *zip);

bool zip_list_directory(const ZipArchive *zip,
                        const char *prefix,
                        ZipListing *listing,
                        Scratch *scratch);
void zip_listing_free(ZipListing *listing);

#endif
