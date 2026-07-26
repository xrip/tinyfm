#include "scratch.h"

#include <stdint.h>

void scratch_init(Scratch *scratch, void *memory, size_t capacity)
{
    scratch->memory = memory;
    scratch->capacity = capacity;
    scratch->used = 0;
}

void scratch_reset(Scratch *scratch)
{
    scratch->used = 0;
}

ScratchMark scratch_mark(const Scratch *scratch)
{
    return scratch->used;
}

void scratch_rewind(Scratch *scratch, ScratchMark mark)
{
    if (mark <= scratch->used) {
        scratch->used = mark;
    }
}

void *scratch_alloc(Scratch *scratch, size_t size)
{
    if (size == 0) {
        size = 1;
    }

    size_t aligned = (size + (sizeof(void *) - 1u)) & ~(sizeof(void *) - 1u);
    if (aligned < size || aligned > scratch->capacity - scratch->used) {
        return NULL;
    }

    void *pointer = scratch->memory + scratch->used;
    scratch->used += aligned;
    return pointer;
}

size_t scratch_used(const Scratch *scratch)
{
    return scratch->used;
}

size_t scratch_remaining(const Scratch *scratch)
{
    return scratch->capacity - scratch->used;
}
