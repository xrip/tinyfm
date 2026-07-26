#ifndef TINYFM_H
#define TINYFM_H

#include <stddef.h>
#include <stdint.h>

#define TINYFM_COLUMNS 80
#define TINYFM_ROWS 30
#define TINYFM_FRAMEBUFFER_BYTES (TINYFM_COLUMNS * TINYFM_ROWS * 2u)

typedef void *(*TinyfmAllocate)(void *context, size_t size);
typedef void (*TinyfmRelease)(void *context, void *memory);

typedef struct {
    void *context;
    TinyfmAllocate allocate;
    TinyfmRelease release;
} TinyfmAllocator;

size_t tinyfm_allocation_bytes(void);

int tinyfm_run(int argument_count,
               char **arguments,
               const TinyfmAllocator *allocator,
               uint8_t *framebuffer);

#endif
