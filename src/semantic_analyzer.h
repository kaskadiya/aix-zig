#ifndef SEMANTIC_ANALYZER_H
#define SEMANTIC_ANALYZER_H

#include "compiler_types.h"
#include "diagnostic.h"
#include "memory_arena.h"
#include "symbol_table.h"
#include "syntax_tree.h"
#include "type_system.h"

typedef struct ErrorNameEntry {
    StringSlice name;
    uint32_t_c89 code;
    struct ErrorNameEntry *next;
} ErrorNameEntry;

typedef struct SemanticAnalyzer {
    MemoryArena *arena;
    DiagnosticContext *diagnostics;
    LexicalScope *global_scope;
    LexicalScope *current_scope;

    /* Global error ID table */
    ErrorNameEntry *first_error_name;
    uint32_t_c89 next_error_code;

    /* Extra function declarations discovered inside structs */
    Declaration *first_method_decl;
    Declaration *last_method_decl;

    /* Current function analysis state */
    SemanticType *current_return_type;
    int32_t_c89 current_local_bytes;
    uint32_t_c89 loop_depth;

    /* Cached primitive types */
    SemanticType *type_void;
    SemanticType *type_bool;
    SemanticType *type_i8;
    SemanticType *type_u8;
    SemanticType *type_i16;
    SemanticType *type_u16;
    SemanticType *type_i32;
    SemanticType *type_u32;
    SemanticType *type_comptime_int;
    SemanticType *type_error_set;
    SemanticType *type_c_string; /* [*:0]const u8 */
} SemanticAnalyzer;

void semantic_analyzer_initialize(SemanticAnalyzer *analyzer,
                                  MemoryArena *arena,
                                  DiagnosticContext *diagnostics);

void semantic_analyzer_analyze_unit(SemanticAnalyzer *analyzer,
                                    TranslationUnit *unit);

#endif /* SEMANTIC_ANALYZER_H */
