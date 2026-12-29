#ifndef POWERPC_EMITTER_H
#define POWERPC_EMITTER_H

#include <stdio.h>

#include "compiler_types.h"
#include "diagnostic.h"
#include "memory_arena.h"
#include "syntax_tree.h"

typedef struct StringPoolEntry {
    uint32_t_c89 id;
    const char *bytes;
    size_t length;
    struct StringPoolEntry *next;
} StringPoolEntry;

typedef struct FunctionTocEntry {
    StringSlice emitted_name;
    struct FunctionTocEntry *next;
} FunctionTocEntry;

typedef struct LoopLabels {
    uint32_t_c89 continue_label;
    uint32_t_c89 break_label;
    struct LoopLabels *parent;
} LoopLabels;

typedef struct DeferEntry {
    Statement *stmt;
    bool_c89 is_errdefer;
    struct DeferEntry *next;
} DeferEntry;

typedef struct PowerPcEmitter {
    FILE *output;
    MemoryArena *arena;
    DiagnosticContext *diagnostics;

    uint32_t_c89 next_label_id;
    uint32_t_c89 next_string_id;
    StringPoolEntry *first_string;
    StringPoolEntry *last_string;
    FunctionTocEntry *first_fn_toc;

    /* Per-function emission state */
    SemanticType *current_return_type;
    int32_t_c89 frame_size;
    int32_t_c89 temp_base_offset;
    int32_t_c89 temp_depth;
    uint32_t_c89 epilogue_label;
    LoopLabels *current_loop;
    DeferEntry *active_defers;
} PowerPcEmitter;

void powerpc_emitter_initialize(PowerPcEmitter *emitter,
                                FILE *output,
                                MemoryArena *arena,
                                DiagnosticContext *diagnostics);

void powerpc_emitter_emit_unit(PowerPcEmitter *emitter,
                               TranslationUnit *unit);

#endif /* POWERPC_EMITTER_H */
