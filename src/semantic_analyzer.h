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

typedef struct LoadedModuleEntry {
    const char *path;
    SemanticType *module_type;
    struct LoadedModuleEntry *next;
} LoadedModuleEntry;

typedef struct GenericInstanceEntry {
    Declaration *template_decl;
    const char *mangled_key;
    SymbolEntry *function_symbol;
    SemanticType *type_result;
    struct GenericInstanceEntry *next;
} GenericInstanceEntry;

typedef struct LabelAnalysisEntry {
    StringSlice label;
    bool_c89 is_block;
    SemanticType *result_type;
    struct LabelAnalysisEntry *parent;
} LabelAnalysisEntry;

typedef struct SemanticAnalyzer {
    MemoryArena *arena;
    DiagnosticContext *diagnostics;
    LexicalScope *global_scope;
    LexicalScope *current_scope;
    const char *current_file_path;
    const char *std_lib_path;

    /* Global error ID table */
    ErrorNameEntry *first_error_name;
    uint32_t_c89 next_error_code;

    /* Loaded @import modules */
    LoadedModuleEntry *first_module;
    uint32_t_c89 next_module_id;

    /* Monomorphized generic instances */
    GenericInstanceEntry *first_generic_instance;
    uint32_t_c89 next_generic_id;

    /* Extra function/global declarations (methods, imports, generics) */
    Declaration *first_extra_decl;
    Declaration *last_extra_decl;

    /* Current function analysis state */
    SemanticType *current_container_type;
    SemanticType *current_return_type;
    int32_t_c89 current_local_bytes;
    uint32_t_c89 loop_depth;
    uint32_t_c89 next_test_id;
    LabelAnalysisEntry *current_label;

    /* Cached primitive types */
    SemanticType *type_void;
    SemanticType *type_bool;
    SemanticType *type_i8;
    SemanticType *type_u8;
    SemanticType *type_i16;
    SemanticType *type_u16;
    SemanticType *type_i32;
    SemanticType *type_u32;
    SemanticType *type_i64;
    SemanticType *type_u64;
    SemanticType *type_f16;
    SemanticType *type_f32;
    SemanticType *type_f64;
    SemanticType *type_f80;
    SemanticType *type_f128;
    SemanticType *type_comptime_int;
    SemanticType *type_comptime_float;
    SemanticType *type_type;
    SemanticType *type_error_set;
    SemanticType *type_c_string; /* [*:0]const u8 */
} SemanticAnalyzer;

void semantic_analyzer_initialize(SemanticAnalyzer *analyzer,
                                  MemoryArena *arena,
                                  DiagnosticContext *diagnostics);

void semantic_analyzer_analyze_unit(SemanticAnalyzer *analyzer,
                                    TranslationUnit *unit);

#endif /* SEMANTIC_ANALYZER_H */
