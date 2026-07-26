#include "scratch.h"
#include "zip.h"

#include <stdint.h>
#include <stdio.h>

#define TEST_SCRATCH_BYTES 9600u

typedef struct {
    FILE *file;
    uint32_t size;
    size_t largest_read;
    size_t read_count;
} ReaderState;

static bool read_at(void *context, uint32_t offset, void *buffer, size_t size)
{
    ReaderState *reader = context;
    if (offset > reader->size || size > (size_t)(reader->size - offset)) {
        return false;
    }
    if (size > reader->largest_read) {
        reader->largest_read = size;
    }
    ++reader->read_count;
    return fseek(reader->file, (long)offset, SEEK_SET) == 0 &&
           fread(buffer, 1, size, reader->file) == size;
}

int main(int argument_count, char **arguments)
{
    if (argument_count != 2) {
        return 2;
    }

    uint8_t memory[TEST_SCRATCH_BYTES];
    Scratch scratch;
    scratch_init(&scratch, memory, sizeof(memory));

    FILE *file = fopen(arguments[1], "rb");
    if (file == NULL || fseek(file, 0, SEEK_END) != 0) {
        return 1;
    }
    long file_size = ftell(file);
    if (file_size < 0 || (uint64_t)file_size > UINT32_MAX) {
        fclose(file);
        return 1;
    }
    ReaderState reader_state = {
        .file = file,
        .size = (uint32_t)file_size
    };
    ZipReader reader = {
        .context = &reader_state,
        .size = (uint32_t)file_size,
        .read_at = read_at
    };
    ZipArchive archive;
    if (!zip_open(&archive, &reader, &scratch)) {
        perror("zip_open");
        fclose(file);
        return 1;
    }
    fclose(file);

    ZipListing listing;
    if (!zip_list_directory(&archive, "", &listing, &scratch)) {
        perror("zip_list_directory");
        zip_close(&archive);
        return 1;
    }

    bool valid = listing.count > 0 &&
                 scratch_used(&scratch) <= sizeof(memory) &&
                 reader_state.read_count > 0 &&
                 reader_state.largest_read <= 8192u;
    zip_listing_free(&listing);
    zip_close(&archive);

    return valid ? 0 : 1;
}
