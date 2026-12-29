#ifndef MEMORY_ARENA_H
#define MEMORY_ARENA_H

#include "compiler_types.h"

typedef struct MemoryBlock MemoryBlock;

typedef struct MemoryArena {
    MemoryBlock *first_block;
    MemoryBlock *current_block;
    size_t default_block_size;
} MemoryArena;

void memory_arena_initialize(MemoryArena *arena, size_t default_block_size);
void *memory_arena_allocate(MemoryArena *arena, size_t byte_count);
void *memory_arena_allocate_zeroed(MemoryArena *arena, size_t byte_count);
char *memory_arena_duplicate_string(MemoryArena *arena, const char *data, size_t length);
void memory_arena_release(MemoryArena *arena);

bool_c89 string_slice_equals_cstr(StringSlice slice, const char *text);
bool_c89 string_slice_equals(StringSlice a, StringSlice b);

#endif /* MEMORY_ARENA_H */
