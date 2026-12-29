#ifndef SYMBOL_TABLE_H
#define SYMBOL_TABLE_H

#include "compiler_types.h"
#include "syntax_tree.h"
#include "type_system.h"

typedef enum SymbolKind {
    SYMBOL_FUNCTION = 0,
    SYMBOL_PARAMETER,
    SYMBOL_LOCAL_VARIABLE,
    SYMBOL_GLOBAL_VARIABLE,
    SYMBOL_TYPE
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
    /* Parameter index (0-based) for SYMBOL_PARAMETER */
    uint32_t_c89 param_index;
    /* Optional constant value for compile-time integer constants */
    bool_c89 has_const_int_value;
    int32_t_c89 const_int_value;
    struct SymbolEntry *next_in_scope;
};

typedef struct LexicalScope {
    struct LexicalScope *parent;
    SymbolEntry *first_symbol;
} LexicalScope;

#endif /* SYMBOL_TABLE_H */
