#include "tinyfm.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

typedef struct {
    void *memory;
    uint8_t framebuffer[TINYFM_FRAMEBUFFER_BYTES];
    size_t requested_size;
    int allocation_count;
    int release_count;
    bool correct_release;
} AllocatorState;

static void *test_allocate(void *context, size_t size)
{
    AllocatorState *state = context;
    ++state->allocation_count;
    state->requested_size = size;
    state->memory = malloc(size);
    return state->memory;
}

static void test_release(void *context, void *memory)
{
    AllocatorState *state = context;
    ++state->release_count;
    state->correct_release = memory == state->memory;
    free(memory);
}

int main(void)
{
    AllocatorState state = {0};
    TinyfmAllocator allocator = {
        .context = &state,
        .allocate = test_allocate,
        .release = test_release
    };
    char program_name[] = "tinyfm-test";
    char *arguments[] = {program_name, NULL};

    (void)tinyfm_run(1, arguments, &allocator, state.framebuffer);

    return state.allocation_count == 1 &&
           state.release_count == 1 &&
           state.correct_release &&
           state.requested_size == tinyfm_allocation_bytes()
         ? 0
         : 1;
}
