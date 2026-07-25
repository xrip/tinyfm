#ifndef TINYFM_ZIP_H
#define TINYFM_ZIP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

typedef struct {
    char *name;
    bool is_directory;
    uint32_t size;
    time_t modified_at;
} ZipEntry;

typedef struct {
    ZipEntry *entries;
    size_t count;
} ZipListing;

typedef struct {
    uint8_t *central_directory;
    uint32_t central_directory_size;
} ZipArchive;

bool zip_open(ZipArchive *zip, const char *path);
void zip_close(ZipArchive *zip);

bool zip_list_directory(const ZipArchive *zip, const char *prefix, ZipListing *listing);
void zip_listing_free(ZipListing *listing);

#endif
