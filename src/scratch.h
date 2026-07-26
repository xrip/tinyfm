#ifndef TINYFM_SCRATCH_H
#define TINYFM_SCRATCH_H

#include <stddef.h>

typedef size_t ScratchMark;

typedef struct {
    unsigned char *memory;
    size_t capacity;
    size_t used;
} Scratch;

void scratch_init(Scratch *scratch, void *memory, size_t capacity);
void scratch_reset(Scratch *scratch);
ScratchMark scratch_mark(const Scratch *scratch);
void scratch_rewind(Scratch *scratch, ScratchMark mark);
void *scratch_alloc(Scratch *scratch, size_t size);
size_t scratch_used(const Scratch *scratch);
size_t scratch_remaining(const Scratch *scratch);

#endif
