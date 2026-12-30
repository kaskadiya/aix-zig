#ifndef SYMBOL_TABLE_H
#define SYMBOL_TABLE_H

#include "compiler_types.h"
#include "syntax_tree.h"
#include "type_system.h"

typedef enum SymbolKind {
    SYMBOL_FUNCTION = 0,
    SYMBOL_GENERIC_FUNCTION,
    SYMBOL_PARAMETER,
    SYMBOL_LOCAL_VARIABLE,
    SYMBOL_GLOBAL_VARIABLE,
    SYMBOL_TYPE,
    SYMBOL_MODULE
} SymbolKind;

struct SymbolEntry {
    SymbolKind kind;
    StringSlice name;
    StringSlice emitted_name;
    SemanticType *type;
    bool_c89 is_const;
    bool_c89 is_public;
    LinkageKind linkage;
    SourceLocation location;
    /* Offset in bytes from the start of the function's local storage area */
    int32_t_c89 stack_offset;
    /* Parameter register/word index (0-based) for GPRs or FP index for floats */
    uint32_t_c89 param_index;
    /* Optional constant value for compile-time integer constants */
    bool_c89 has_const_int_value;
    int32_t_c89 const_int_value;
    /* PowerPC 604e register allocation metadata:
     * allocated_reg: 0 = stack, 14..30 = callee-saved GPR (or slice.ptr)
     * allocated_reg2: 0 = none, 15..30 = second callee-saved GPR (slice.len)
     * allocated_fpr: 0 = stack, 14..23 = callee-saved FPR (f32/f64) */
    bool_c89 is_address_taken;
    int32_t_c89 allocated_reg;
    int32_t_c89 allocated_reg2;
    int32_t_c89 allocated_fpr;
    /* Template or function AST declaration */
    Declaration *generic_decl;
    LexicalScope *defining_scope;
    struct SymbolEntry *next_in_scope;
};

struct LexicalScope {
    struct LexicalScope *parent;
    SymbolEntry *first_symbol;
};

#endif /* SYMBOL_TABLE_H */
