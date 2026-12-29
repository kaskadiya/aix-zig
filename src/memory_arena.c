#include "memory_arena.h"

#include <stdlib.h>
#include <string.h>

struct MemoryBlock {
    struct MemoryBlock *next_block;
    size_t capacity;
    size_t used;
    unsigned char storage[1];
};

static size_t align_size_to_eight(size_t value) {
    return (value + 7U) & ~((size_t)7U);
}

static MemoryBlock *allocate_block(size_t capacity) {
    size_t total_bytes;
    MemoryBlock *block;

    total_bytes = sizeof(MemoryBlock) + capacity;
    block = (MemoryBlock *)malloc(total_bytes);
    if (block == NULL) {
        return NULL;
    }
    block->next_block = NULL;
    block->capacity = capacity;
    block->used = 0;
    return block;
}

void memory_arena_initialize(MemoryArena *arena, size_t default_block_size) {
    arena->first_block = NULL;
    arena->current_block = NULL;
    arena->default_block_size = (default_block_size < 4096U) ? 4096U : default_block_size;
}

void *memory_arena_allocate(MemoryArena *arena, size_t byte_count) {
    size_t aligned_count;
    size_t next_capacity;
    MemoryBlock *block;
    void *result;

    aligned_count = align_size_to_eight(byte_count == 0 ? 1U : byte_count);

    if (arena->current_block == NULL ||
        arena->current_block->used + aligned_count > arena->current_block->capacity) {
        next_capacity = arena->default_block_size;
        if (aligned_count > next_capacity) {
            next_capacity = aligned_count;
        }
        block = allocate_block(next_capacity);
        if (block == NULL) {
            return NULL;
        }
        if (arena->first_block == NULL) {
            arena->first_block = block;
        } else {
            arena->current_block->next_block = block;
        }
        arena->current_block = block;
    }

    result = (void *)(arena->current_block->storage + arena->current_block->used);
    arena->current_block->used += aligned_count;
    return result;
}

void *memory_arena_allocate_zeroed(MemoryArena *arena, size_t byte_count) {
    void *memory;

    memory = memory_arena_allocate(arena, byte_count);
    if (memory != NULL && byte_count > 0) {
        memset(memory, 0, byte_count);
    }
    return memory;
}

char *memory_arena_duplicate_string(MemoryArena *arena, const char *data, size_t length) {
    char *copy;

    copy = (char *)memory_arena_allocate(arena, length + 1U);
    if (copy == NULL) {
        return NULL;
    }
    if (length > 0) {
        memcpy(copy, data, length);
    }
    copy[length] = '\0';
    return copy;
}

void memory_arena_release(MemoryArena *arena) {
    MemoryBlock *block;
    MemoryBlock *next;

    block = arena->first_block;
    while (block != NULL) {
        next = block->next_block;
        free(block);
        block = next;
    }
    arena->first_block = NULL;
    arena->current_block = NULL;
}

bool_c89 string_slice_equals_cstr(StringSlice slice, const char *text) {
    size_t len = strlen(text);
    return slice.length == len && memcmp(slice.data, text, len) == 0;
}

bool_c89 string_slice_equals(StringSlice a, StringSlice b) {
    return a.length == b.length &&
           (a.length == 0 || memcmp(a.data, b.data, a.length) == 0);
}
