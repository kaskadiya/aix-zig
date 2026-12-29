#include "semantic_analyzer.h"

#include <string.h>

/* --------------------------------------------------------------------------
 * Forward declarations
 * -------------------------------------------------------------------------- */

static SemanticType *resolve_type_expression(SemanticAnalyzer *analyzer,
                                             TypeExpression *type_expr);
static SemanticType *analyze_expression(SemanticAnalyzer *analyzer,
                                        Expression *expr,
                                        SemanticType *expected_type);
static void analyze_statement(SemanticAnalyzer *analyzer, Statement *stmt);

/* --------------------------------------------------------------------------
 * Utilities
 * -------------------------------------------------------------------------- */

static uint32_t_c89 align_up_u32(uint32_t_c89 value, uint32_t_c89 alignment) {
    if (alignment <= 1U) {
        return value;
    }
    return (value + alignment - 1U) & ~(alignment - 1U);
}

static SemanticType *make_integer_type(MemoryArena *arena,
                                       uint32_t_c89 bit_width,
                                       bool_c89 is_signed) {
    SemanticType *type;
    uint32_t_c89 bytes = (bit_width + 7U) / 8U;

    type = (SemanticType *)memory_arena_allocate_zeroed(arena, sizeof(SemanticType));
    type->kind = SEM_TYPE_INTEGER;
    type->size_bytes = bytes;
    type->align_bytes = bytes;
    type->data.integer.bit_width = bit_width;
    type->data.integer.is_signed = is_signed;
    return type;
}

static SemanticType *make_pointer_type(MemoryArena *arena,
                                       PointerKind pkind,
                                       bool_c89 is_const,
                                       bool_c89 has_zero_sentinel,
                                       SemanticType *element_type) {
    SemanticType *type;

    type = (SemanticType *)memory_arena_allocate_zeroed(arena, sizeof(SemanticType));
    type->kind = SEM_TYPE_POINTER;
    type->size_bytes = 4U;
    type->align_bytes = 4U;
    type->data.pointer.pointer_kind = pkind;
    type->data.pointer.is_const = is_const;
    type->data.pointer.has_zero_sentinel = has_zero_sentinel;
    type->data.pointer.element_type = element_type;
    return type;
}

/* --------------------------------------------------------------------------
 * Scope management
 * -------------------------------------------------------------------------- */

static LexicalScope *push_scope(SemanticAnalyzer *analyzer) {
    LexicalScope *scope;

    scope = (LexicalScope *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(LexicalScope));
    scope->parent = analyzer->current_scope;
    analyzer->current_scope = scope;
    return scope;
}

static void pop_scope(SemanticAnalyzer *analyzer) {
    if (analyzer->current_scope != NULL) {
        analyzer->current_scope = analyzer->current_scope->parent;
    }
}

static SymbolEntry *lookup_symbol_in_scope(LexicalScope *scope, StringSlice name) {
    SymbolEntry *entry;

    if (scope == NULL) {
        return NULL;
    }
    for (entry = scope->first_symbol; entry != NULL; entry = entry->next_in_scope) {
        if (string_slice_equals(entry->name, name)) {
            return entry;
        }
    }
    return NULL;
}

static SymbolEntry *lookup_symbol(SemanticAnalyzer *analyzer, StringSlice name) {
    LexicalScope *scope;

    for (scope = analyzer->current_scope; scope != NULL; scope = scope->parent) {
        SymbolEntry *found = lookup_symbol_in_scope(scope, name);
        if (found != NULL) {
            return found;
        }
    }
    return NULL;
}

static SymbolEntry *define_symbol(SemanticAnalyzer *analyzer,
                                  SymbolKind kind,
                                  StringSlice name,
                                  SemanticType *type,
                                  bool_c89 is_const,
                                  bool_c89 is_public,
                                  LinkageKind linkage,
                                  SourceLocation loc) {
    SymbolEntry *existing;
    SymbolEntry *entry;

    existing = lookup_symbol_in_scope(analyzer->current_scope, name);
    if (existing != NULL) {
        diagnostic_report_error_with_slice(analyzer->diagnostics, loc,
                                           "redefinition of symbol in same scope",
                                           name);
        return existing;
    }

    entry = (SymbolEntry *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SymbolEntry));
    entry->kind = kind;
    entry->name = name;
    entry->type = type;
    entry->is_const = is_const;
    entry->is_public = is_public;
    entry->linkage = linkage;
    entry->location = loc;
    entry->next_in_scope = analyzer->current_scope->first_symbol;
    analyzer->current_scope->first_symbol = entry;
    return entry;
}

static int32_t_c89 allocate_local_storage(SemanticAnalyzer *analyzer, SemanticType *type) {
    uint32_t_c89 size = (type->size_bytes < 4U) ? 4U : type->size_bytes;
    uint32_t_c89 align = (type->align_bytes < 4U) ? 4U : type->align_bytes;
    int32_t_c89 offset;

    analyzer->current_local_bytes =
        (int32_t_c89)align_up_u32((uint32_t_c89)analyzer->current_local_bytes, align);
    offset = analyzer->current_local_bytes;
    analyzer->current_local_bytes += (int32_t_c89)size;
    return offset;
}

/* --------------------------------------------------------------------------
 * Initialization
 * -------------------------------------------------------------------------- */

void semantic_analyzer_initialize(SemanticAnalyzer *analyzer,
                                  MemoryArena *arena,
                                  DiagnosticContext *diagnostics) {
    memset(analyzer, 0, sizeof(SemanticAnalyzer));
    analyzer->arena = arena;
    analyzer->diagnostics = diagnostics;

    analyzer->type_void = (SemanticType *)memory_arena_allocate_zeroed(arena, sizeof(SemanticType));
    analyzer->type_void->kind = SEM_TYPE_VOID;
    analyzer->type_void->size_bytes = 0U;
    analyzer->type_void->align_bytes = 1U;

    analyzer->type_bool = (SemanticType *)memory_arena_allocate_zeroed(arena, sizeof(SemanticType));
    analyzer->type_bool->kind = SEM_TYPE_BOOL;
    analyzer->type_bool->size_bytes = 1U;
    analyzer->type_bool->align_bytes = 1U;

    analyzer->type_i8  = make_integer_type(arena, 8U,  BOOL_TRUE);
    analyzer->type_u8  = make_integer_type(arena, 8U,  BOOL_FALSE);
    analyzer->type_i16 = make_integer_type(arena, 16U, BOOL_TRUE);
    analyzer->type_u16 = make_integer_type(arena, 16U, BOOL_FALSE);
    analyzer->type_i32 = make_integer_type(arena, 32U, BOOL_TRUE);
    analyzer->type_u32 = make_integer_type(arena, 32U, BOOL_FALSE);

    analyzer->type_comptime_int = (SemanticType *)memory_arena_allocate_zeroed(arena, sizeof(SemanticType));
    analyzer->type_comptime_int->kind = SEM_TYPE_COMPTIME_INT;
    analyzer->type_comptime_int->size_bytes = 4U;
    analyzer->type_comptime_int->align_bytes = 4U;

    analyzer->type_c_string = make_pointer_type(arena, POINTER_MANY, BOOL_TRUE,
                                                BOOL_TRUE, analyzer->type_u8);

    analyzer->global_scope = push_scope(analyzer);
}

/* --------------------------------------------------------------------------
 * Constant integer evaluation
 * -------------------------------------------------------------------------- */

static bool_c89 evaluate_constant_int(SemanticAnalyzer *analyzer,
                                      Expression *expr,
                                      int32_t_c89 *out_value) {
    if (expr == NULL) {
        return BOOL_FALSE;
    }
    switch (expr->kind) {
        case EXPR_INTEGER_LITERAL:
            *out_value = (int32_t_c89)expr->data.integer_literal.value;
            return BOOL_TRUE;
        case EXPR_CHARACTER_LITERAL:
            *out_value = (int32_t_c89)expr->data.character_literal.value;
            return BOOL_TRUE;
        case EXPR_IDENTIFIER: {
            SymbolEntry *sym = lookup_symbol(analyzer, expr->data.identifier.name);
            if (sym != NULL && sym->has_const_int_value) {
                *out_value = sym->const_int_value;
                return BOOL_TRUE;
            }
            return BOOL_FALSE;
        }
        case EXPR_UNARY: {
            int32_t_c89 v;
            if (!evaluate_constant_int(analyzer, expr->data.unary.operand, &v)) {
                return BOOL_FALSE;
            }
            if (expr->data.unary.op == UNARY_NEGATE || expr->data.unary.op == UNARY_NEGATE_WRAP) {
                *out_value = -v;
                return BOOL_TRUE;
            }
            if (expr->data.unary.op == UNARY_BITWISE_NOT) {
                *out_value = ~v;
                return BOOL_TRUE;
            }
            return BOOL_FALSE;
        }
        case EXPR_BINARY: {
            int32_t_c89 l, r;
            if (!evaluate_constant_int(analyzer, expr->data.binary.left, &l) ||
                !evaluate_constant_int(analyzer, expr->data.binary.right, &r)) {
                return BOOL_FALSE;
            }
            switch (expr->data.binary.op) {
                case BINARY_ADD:
                case BINARY_ADD_WRAP:      *out_value = l + r; return BOOL_TRUE;
                case BINARY_SUBTRACT:
                case BINARY_SUBTRACT_WRAP: *out_value = l - r; return BOOL_TRUE;
                case BINARY_MULTIPLY:
                case BINARY_MULTIPLY_WRAP: *out_value = l * r; return BOOL_TRUE;
                case BINARY_DIVIDE:        if (r != 0) { *out_value = l / r; return BOOL_TRUE; } return BOOL_FALSE;
                case BINARY_REMAINDER:     if (r != 0) { *out_value = l % r; return BOOL_TRUE; } return BOOL_FALSE;
                case BINARY_BITWISE_AND:   *out_value = l & r; return BOOL_TRUE;
                case BINARY_BITWISE_OR:    *out_value = l | r; return BOOL_TRUE;
                case BINARY_BITWISE_XOR:   *out_value = l ^ r; return BOOL_TRUE;
                case BINARY_SHIFT_LEFT:    *out_value = l << r; return BOOL_TRUE;
                case BINARY_SHIFT_RIGHT:   *out_value = l >> r; return BOOL_TRUE;
                default:                   return BOOL_FALSE;
            }
        }
        default:
            return BOOL_FALSE;
    }
}

/* --------------------------------------------------------------------------
 * Type resolution
 * -------------------------------------------------------------------------- */

static SemanticType *lookup_builtin_type(SemanticAnalyzer *analyzer, StringSlice name) {
    if (string_slice_equals_cstr(name, "void")) return analyzer->type_void;
    if (string_slice_equals_cstr(name, "bool")) return analyzer->type_bool;
    if (string_slice_equals_cstr(name, "i8")) return analyzer->type_i8;
    if (string_slice_equals_cstr(name, "u8")) return analyzer->type_u8;
    if (string_slice_equals_cstr(name, "c_char")) return analyzer->type_u8;
    if (string_slice_equals_cstr(name, "i16")) return analyzer->type_i16;
    if (string_slice_equals_cstr(name, "u16")) return analyzer->type_u16;
    if (string_slice_equals_cstr(name, "c_short")) return analyzer->type_i16;
    if (string_slice_equals_cstr(name, "c_ushort")) return analyzer->type_u16;
    if (string_slice_equals_cstr(name, "i32")) return analyzer->type_i32;
    if (string_slice_equals_cstr(name, "u32")) return analyzer->type_u32;
    if (string_slice_equals_cstr(name, "isize")) return analyzer->type_i32;
    if (string_slice_equals_cstr(name, "usize")) return analyzer->type_u32;
    if (string_slice_equals_cstr(name, "c_int")) return analyzer->type_i32;
    if (string_slice_equals_cstr(name, "c_uint")) return analyzer->type_u32;
    if (string_slice_equals_cstr(name, "c_long")) return analyzer->type_i32;
    if (string_slice_equals_cstr(name, "c_ulong")) return analyzer->type_u32;
    if (string_slice_equals_cstr(name, "comptime_int")) return analyzer->type_comptime_int;
    return NULL;
}

static SemanticType *resolve_type_expression(SemanticAnalyzer *analyzer,
                                             TypeExpression *type_expr) {
    SemanticType *result = NULL;

    if (type_expr == NULL) {
        return analyzer->type_void;
    }
    if (type_expr->resolved_type != NULL) {
        return type_expr->resolved_type;
    }

    switch (type_expr->kind) {
        case TYPE_EXPR_NAMED: {
            SymbolEntry *sym;
            result = lookup_builtin_type(analyzer, type_expr->data.named.name);
            if (result == NULL) {
                sym = lookup_symbol(analyzer, type_expr->data.named.name);
                if (sym != NULL && sym->kind == SYMBOL_TYPE) {
                    result = sym->type;
                } else {
                    diagnostic_report_error_with_slice(analyzer->diagnostics,
                                                       type_expr->location,
                                                       "unknown type name",
                                                       type_expr->data.named.name);
                    result = analyzer->type_i32;
                }
            }
            break;
        }
        case TYPE_EXPR_POINTER: {
            SemanticType *elem = resolve_type_expression(analyzer, type_expr->data.pointer.element_type);
            result = make_pointer_type(analyzer->arena,
                                       type_expr->data.pointer.pointer_kind,
                                       type_expr->data.pointer.is_const,
                                       type_expr->data.pointer.has_zero_sentinel,
                                       elem);
            break;
        }
        case TYPE_EXPR_SLICE: {
            SemanticType *elem = resolve_type_expression(analyzer, type_expr->data.slice.element_type);
            result = (SemanticType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticType));
            result->kind = SEM_TYPE_SLICE;
            result->size_bytes = 8U;
            result->align_bytes = 4U;
            result->data.slice.is_const = type_expr->data.slice.is_const;
            result->data.slice.element_type = elem;
            break;
        }
        case TYPE_EXPR_ARRAY: {
            SemanticType *elem = resolve_type_expression(analyzer, type_expr->data.array.element_type);
            int32_t_c89 len = 0;
            uint32_t_c89 elem_count;

            if (!evaluate_constant_int(analyzer, type_expr->data.array.length_expr, &len) || len < 0) {
                diagnostic_report_error(analyzer->diagnostics, type_expr->location,
                                        "array length must be a non-negative compile-time integer");
                len = 1;
            }
            elem_count = (uint32_t_c89)len;
            result = (SemanticType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticType));
            result->kind = SEM_TYPE_ARRAY;
            result->align_bytes = elem->align_bytes;
            result->size_bytes = (elem_count + (type_expr->data.array.has_zero_sentinel ? 1U : 0U)) * elem->size_bytes;
            result->data.array.length = elem_count;
            result->data.array.has_zero_sentinel = type_expr->data.array.has_zero_sentinel;
            result->data.array.element_type = elem;
            break;
        }
        case TYPE_EXPR_STRUCT: {
            StructFieldDecl *decl_field;
            SemanticStructField *tail = NULL;
            uint32_t_c89 offset = 0U;
            uint32_t_c89 max_align = 1U;

            result = (SemanticType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticType));
            result->kind = SEM_TYPE_STRUCT;
            result->data.struct_type.is_extern = type_expr->data.struct_type.is_extern;
            result->data.struct_type.is_packed = type_expr->data.struct_type.is_packed;

            for (decl_field = type_expr->data.struct_type.first_field;
                 decl_field != NULL;
                 decl_field = decl_field->next) {
                SemanticType *ftype = resolve_type_expression(analyzer, decl_field->type_expr);
                SemanticStructField *sfield;

                /* Zig 0.17.1 rule: pointers forbidden inside packed structs */
                if (type_expr->data.struct_type.is_packed && ftype->kind == SEM_TYPE_POINTER) {
                    diagnostic_report_error(analyzer->diagnostics, decl_field->location,
                                            "pointers are forbidden inside packed structs in Zig 0.17");
                }

                offset = align_up_u32(offset, ftype->align_bytes);
                if (ftype->align_bytes > max_align) {
                    max_align = ftype->align_bytes;
                }

                sfield = (SemanticStructField *)memory_arena_allocate_zeroed(analyzer->arena,
                                                                             sizeof(SemanticStructField));
                sfield->name = decl_field->name;
                sfield->field_type = ftype;
                sfield->byte_offset = offset;

                offset += ftype->size_bytes;

                if (tail == NULL) {
                    result->data.struct_type.first_field = sfield;
                } else {
                    tail->next = sfield;
                }
                tail = sfield;
                result->data.struct_type.field_count += 1U;
            }

            result->align_bytes = max_align;
            result->size_bytes = align_up_u32(offset, max_align);
            break;
        }
        case TYPE_EXPR_ENUM: {
            EnumVariantDecl *decl_var;
            SemanticEnumVariant *tail = NULL;
            int32_t_c89 next_value = 0;
            SemanticType *backing;

            if (type_expr->data.enum_type.backing_type != NULL) {
                backing = resolve_type_expression(analyzer, type_expr->data.enum_type.backing_type);
            } else {
                backing = analyzer->type_i32;
            }

            result = (SemanticType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticType));
            result->kind = SEM_TYPE_ENUM;
            result->size_bytes = backing->size_bytes;
            result->align_bytes = backing->align_bytes;
            result->data.enum_type.backing_type = backing;

            for (decl_var = type_expr->data.enum_type.first_variant;
                 decl_var != NULL;
                 decl_var = decl_var->next) {
                SemanticEnumVariant *svar;
                int32_t_c89 val = next_value;

                if (decl_var->value_expr != NULL) {
                    if (!evaluate_constant_int(analyzer, decl_var->value_expr, &val)) {
                        diagnostic_report_error(analyzer->diagnostics, decl_var->location,
                                                "enum variant value must be a compile-time integer");
                    }
                }
                next_value = val + 1;

                svar = (SemanticEnumVariant *)memory_arena_allocate_zeroed(analyzer->arena,
                                                                           sizeof(SemanticEnumVariant));
                svar->name = decl_var->name;
                svar->value = val;

                if (tail == NULL) {
                    result->data.enum_type.first_variant = svar;
                } else {
                    tail->next = svar;
                }
                tail = svar;
                result->data.enum_type.variant_count += 1U;
            }
            break;
        }
    }

    type_expr->resolved_type = result;
    return result;
}

static bool_c89 is_integer_or_comptime(const SemanticType *type) {
    return type != NULL && (type->kind == SEM_TYPE_INTEGER || type->kind == SEM_TYPE_COMPTIME_INT);
}

static SemanticStructField *find_struct_field(SemanticType *struct_type, StringSlice name) {
    SemanticStructField *field;

    if (struct_type == NULL || struct_type->kind != SEM_TYPE_STRUCT) {
        return NULL;
    }
    for (field = struct_type->data.struct_type.first_field; field != NULL; field = field->next) {
        if (string_slice_equals(field->name, name)) {
            return field;
        }
    }
    return NULL;
}

static SemanticEnumVariant *find_enum_variant(SemanticType *enum_type, StringSlice name) {
    SemanticEnumVariant *variant;

    if (enum_type == NULL || enum_type->kind != SEM_TYPE_ENUM) {
        return NULL;
    }
    for (variant = enum_type->data.enum_type.first_variant; variant != NULL; variant = variant->next) {
        if (string_slice_equals(variant->name, name)) {
            return variant;
        }
    }
    return NULL;
}

/* --------------------------------------------------------------------------
 * Expression analysis
 * -------------------------------------------------------------------------- */

static SemanticType *analyze_builtin_call(SemanticAnalyzer *analyzer,
                                          Expression *expr,
                                          SemanticType *expected_type) {
    StringSlice name = expr->data.builtin_call.builtin_name;
    ExpressionListItem *arg1 = expr->data.builtin_call.first_arg;
    ExpressionListItem *arg2 = (arg1 != NULL) ? arg1->next : NULL;

    if (string_slice_equals_cstr(name, "@as")) {
        SemanticType *target_type = resolve_type_expression(analyzer, expr->data.builtin_call.type_arg);
        if (arg1 != NULL) {
            (void)analyze_expression(analyzer, arg1->expression, target_type);
        } else {
            diagnostic_report_error(analyzer->diagnostics, expr->location,
                                    "@as requires a value argument");
        }
        return target_type;
    }

    if (string_slice_equals_cstr(name, "@sizeOf") || string_slice_equals_cstr(name, "@alignOf")) {
        (void)resolve_type_expression(analyzer, expr->data.builtin_call.type_arg);
        return (expected_type != NULL && is_integer_or_comptime(expected_type))
                   ? expected_type
                   : analyzer->type_u32;
    }

    if (string_slice_equals_cstr(name, "@intCast") ||
        string_slice_equals_cstr(name, "@truncate") ||
        string_slice_equals_cstr(name, "@bitCast") ||
        string_slice_equals_cstr(name, "@ptrCast") ||
        string_slice_equals_cstr(name, "@ptrFromInt")) {
        if (arg1 != NULL) {
            (void)analyze_expression(analyzer, arg1->expression, NULL);
        }
        return (expected_type != NULL) ? expected_type : analyzer->type_i32;
    }

    if (string_slice_equals_cstr(name, "@intFromPtr")) {
        if (arg1 != NULL) {
            (void)analyze_expression(analyzer, arg1->expression, NULL);
        }
        return analyzer->type_u32;
    }

    if (string_slice_equals_cstr(name, "@backingInt")) {
        if (arg1 != NULL) {
            SemanticType *arg_type = analyze_expression(analyzer, arg1->expression, NULL);
            if (arg_type->kind == SEM_TYPE_ENUM) {
                return arg_type->data.enum_type.backing_type;
            }
        }
        return analyzer->type_i32;
    }

    if (string_slice_equals_cstr(name, "@fromBackingInt")) {
        SemanticType *target_type = resolve_type_expression(analyzer, expr->data.builtin_call.type_arg);
        if (arg1 != NULL) {
            (void)analyze_expression(analyzer, arg1->expression, analyzer->type_i32);
        }
        return target_type;
    }

    if (string_slice_equals_cstr(name, "@divTrunc") ||
        string_slice_equals_cstr(name, "@divFloor") ||
        string_slice_equals_cstr(name, "@divExact") ||
        string_slice_equals_cstr(name, "@divCeil") ||
        string_slice_equals_cstr(name, "@mod") ||
        string_slice_equals_cstr(name, "@rem")) {
        SemanticType *lt = analyzer->type_i32;
        if (arg1 != NULL) {
            lt = analyze_expression(analyzer, arg1->expression, expected_type);
        }
        if (arg2 != NULL) {
            (void)analyze_expression(analyzer, arg2->expression, lt);
        }
        if (lt->kind == SEM_TYPE_COMPTIME_INT && expected_type != NULL) {
            return expected_type;
        }
        return lt;
    }

    diagnostic_report_error_with_slice(analyzer->diagnostics, expr->location,
                                       "unsupported builtin function", name);
    return analyzer->type_i32;
}

static SemanticType *analyze_expression(SemanticAnalyzer *analyzer,
                                        Expression *expr,
                                        SemanticType *expected_type) {
    SemanticType *result = analyzer->type_i32;

    if (expr == NULL) {
        return analyzer->type_void;
    }

    switch (expr->kind) {
        case EXPR_INTEGER_LITERAL:
            if (expected_type != NULL && expected_type->kind == SEM_TYPE_INTEGER) {
                result = expected_type;
            } else {
                result = analyzer->type_comptime_int;
            }
            break;

        case EXPR_CHARACTER_LITERAL:
            if (expected_type != NULL && expected_type->kind == SEM_TYPE_INTEGER) {
                result = expected_type;
            } else {
                result = analyzer->type_u8;
            }
            break;

        case EXPR_STRING_LITERAL:
            result = analyzer->type_c_string;
            break;

        case EXPR_BOOLEAN_LITERAL:
            result = analyzer->type_bool;
            break;

        case EXPR_UNDEFINED_LITERAL:
            result = (expected_type != NULL) ? expected_type : analyzer->type_i32;
            break;

        case EXPR_NULL_LITERAL:
            result = (expected_type != NULL) ? expected_type
                                             : make_pointer_type(analyzer->arena, POINTER_C,
                                                                 BOOL_FALSE, BOOL_FALSE, analyzer->type_void);
            break;

        case EXPR_IDENTIFIER: {
            SymbolEntry *sym = lookup_symbol(analyzer, expr->data.identifier.name);
            if (sym == NULL) {
                diagnostic_report_error_with_slice(analyzer->diagnostics, expr->location,
                                                   "undeclared identifier",
                                                   expr->data.identifier.name);
                result = analyzer->type_i32;
            } else {
                expr->data.identifier.resolved_symbol = sym;
                result = sym->type;
            }
            break;
        }

        case EXPR_ENUM_LITERAL: {
            if (expected_type != NULL && expected_type->kind == SEM_TYPE_ENUM) {
                SemanticEnumVariant *var = find_enum_variant(expected_type, expr->data.enum_literal.name);
                if (var != NULL) {
                    expr->data.enum_literal.resolved_value = var->value;
                    result = expected_type;
                } else {
                    diagnostic_report_error_with_slice(analyzer->diagnostics, expr->location,
                                                       "unknown enum variant",
                                                       expr->data.enum_literal.name);
                    result = expected_type;
                }
            } else {
                diagnostic_report_error_with_slice(analyzer->diagnostics, expr->location,
                                                   "enum literal requires known enum result type",
                                                   expr->data.enum_literal.name);
                result = analyzer->type_i32;
            }
            break;
        }

        case EXPR_UNARY: {
            if (expr->data.unary.op == UNARY_ADDRESS_OF) {
                SemanticType *operand_type = analyze_expression(analyzer, expr->data.unary.operand, NULL);
                result = make_pointer_type(analyzer->arena, POINTER_SINGLE,
                                           BOOL_FALSE, BOOL_FALSE, operand_type);
            } else if (expr->data.unary.op == UNARY_LOGICAL_NOT) {
                (void)analyze_expression(analyzer, expr->data.unary.operand, analyzer->type_bool);
                result = analyzer->type_bool;
            } else {
                result = analyze_expression(analyzer, expr->data.unary.operand, expected_type);
            }
            break;
        }

        case EXPR_BINARY: {
            BinaryOperator op = expr->data.binary.op;
            if (op == BINARY_LOGICAL_AND || op == BINARY_LOGICAL_OR) {
                (void)analyze_expression(analyzer, expr->data.binary.left, analyzer->type_bool);
                (void)analyze_expression(analyzer, expr->data.binary.right, analyzer->type_bool);
                result = analyzer->type_bool;
            } else if (op == BINARY_EQUAL || op == BINARY_NOT_EQUAL ||
                       op == BINARY_LESS || op == BINARY_LESS_EQUAL ||
                       op == BINARY_GREATER || op == BINARY_GREATER_EQUAL) {
                SemanticType *lt = analyze_expression(analyzer, expr->data.binary.left, NULL);
                SemanticType *rt = analyze_expression(analyzer, expr->data.binary.right,
                                                      (lt->kind != SEM_TYPE_COMPTIME_INT) ? lt : NULL);
                if (lt->kind == SEM_TYPE_COMPTIME_INT && rt->kind == SEM_TYPE_INTEGER) {
                    expr->data.binary.left->resolved_type = rt;
                }
                result = analyzer->type_bool;
            } else {
                SemanticType *lt = analyze_expression(analyzer, expr->data.binary.left, expected_type);
                SemanticType *rt = analyze_expression(analyzer, expr->data.binary.right,
                                                      (lt->kind != SEM_TYPE_COMPTIME_INT) ? lt : expected_type);
                if (lt->kind == SEM_TYPE_COMPTIME_INT && rt->kind == SEM_TYPE_INTEGER) {
                    result = rt;
                } else if (lt->kind == SEM_TYPE_COMPTIME_INT && expected_type != NULL &&
                           expected_type->kind == SEM_TYPE_INTEGER) {
                    result = expected_type;
                } else {
                    result = lt;
                }
            }
            break;
        }

        case EXPR_CALL: {
            SemanticType *callee_type = analyze_expression(analyzer, expr->data.call.callee, NULL);
            ExpressionListItem *arg = expr->data.call.first_arg;
            SemanticParamType *param = NULL;

            if (callee_type->kind == SEM_TYPE_FUNCTION) {
                param = callee_type->data.function.first_param;
                if (expr->data.call.arg_count != callee_type->data.function.param_count) {
                    diagnostic_report_error(analyzer->diagnostics, expr->location,
                                            "argument count does not match function signature");
                }
                while (arg != NULL) {
                    SemanticType *ptype = (param != NULL) ? param->param_type : NULL;
                    (void)analyze_expression(analyzer, arg->expression, ptype);
                    arg = arg->next;
                    if (param != NULL) {
                        param = param->next;
                    }
                }
                result = callee_type->data.function.return_type;
            } else {
                diagnostic_report_error(analyzer->diagnostics, expr->location,
                                        "called expression is not a function");
                while (arg != NULL) {
                    (void)analyze_expression(analyzer, arg->expression, NULL);
                    arg = arg->next;
                }
                result = analyzer->type_i32;
            }
            break;
        }

        case EXPR_BUILTIN_CALL:
            result = analyze_builtin_call(analyzer, expr, expected_type);
            break;

        case EXPR_INDEX: {
            SemanticType *base_type = analyze_expression(analyzer, expr->data.index_access.base, NULL);
            (void)analyze_expression(analyzer, expr->data.index_access.index, analyzer->type_u32);
            if (base_type->kind == SEM_TYPE_ARRAY) {
                result = base_type->data.array.element_type;
            } else if (base_type->kind == SEM_TYPE_POINTER) {
                result = base_type->data.pointer.element_type;
            } else if (base_type->kind == SEM_TYPE_SLICE) {
                result = base_type->data.slice.element_type;
            } else {
                diagnostic_report_error(analyzer->diagnostics, expr->location,
                                        "cannot index non-array/non-pointer expression");
                result = analyzer->type_i32;
            }
            break;
        }

        case EXPR_DEREFERENCE: {
            SemanticType *op_type = analyze_expression(analyzer, expr->data.dereference.operand, NULL);
            if (op_type->kind == SEM_TYPE_POINTER) {
                result = op_type->data.pointer.element_type;
            } else {
                diagnostic_report_error(analyzer->diagnostics, expr->location,
                                        "cannot dereference non-pointer expression");
                result = analyzer->type_i32;
            }
            break;
        }

        case EXPR_FIELD_ACCESS: {
            SemanticType *base_type;
            /* Check if base is an Enum type name: Color.red */
            if (expr->data.field_access.base->kind == EXPR_IDENTIFIER) {
                SymbolEntry *sym = lookup_symbol(analyzer, expr->data.field_access.base->data.identifier.name);
                if (sym != NULL && sym->kind == SYMBOL_TYPE && sym->type->kind == SEM_TYPE_ENUM) {
                    SemanticEnumVariant *var = find_enum_variant(sym->type, expr->data.field_access.field_name);
                    expr->data.field_access.base->data.identifier.resolved_symbol = sym;
                    expr->data.field_access.base->resolved_type = sym->type;
                    if (var != NULL) {
                        expr->data.field_access.resolved_offset = var->value;
                        result = sym->type;
                        break;
                    }
                    diagnostic_report_error_with_slice(analyzer->diagnostics, expr->location,
                                                       "unknown enum variant",
                                                       expr->data.field_access.field_name);
                    result = sym->type;
                    break;
                }
            }

            base_type = analyze_expression(analyzer, expr->data.field_access.base, NULL);
            /* Auto-dereference single-item pointer to struct */
            if (base_type->kind == SEM_TYPE_POINTER &&
                base_type->data.pointer.element_type->kind == SEM_TYPE_STRUCT) {
                base_type = base_type->data.pointer.element_type;
            }

            if (base_type->kind == SEM_TYPE_STRUCT) {
                SemanticStructField *field = find_struct_field(base_type, expr->data.field_access.field_name);
                if (field != NULL) {
                    expr->data.field_access.resolved_offset = (int32_t_c89)field->byte_offset;
                    result = field->field_type;
                } else {
                    diagnostic_report_error_with_slice(analyzer->diagnostics, expr->location,
                                                       "unknown struct field",
                                                       expr->data.field_access.field_name);
                    result = analyzer->type_i32;
                }
            } else if (base_type->kind == SEM_TYPE_ARRAY &&
                       string_slice_equals_cstr(expr->data.field_access.field_name, "len")) {
                expr->data.field_access.resolved_offset = (int32_t_c89)base_type->data.array.length;
                result = analyzer->type_u32;
            } else if (base_type->kind == SEM_TYPE_SLICE &&
                       string_slice_equals_cstr(expr->data.field_access.field_name, "len")) {
                expr->data.field_access.resolved_offset = 4;
                result = analyzer->type_u32;
            } else if (base_type->kind == SEM_TYPE_SLICE &&
                       string_slice_equals_cstr(expr->data.field_access.field_name, "ptr")) {
                expr->data.field_access.resolved_offset = 0;
                result = make_pointer_type(analyzer->arena, POINTER_MANY,
                                           base_type->data.slice.is_const, BOOL_FALSE,
                                           base_type->data.slice.element_type);
            } else {
                diagnostic_report_error_with_slice(analyzer->diagnostics, expr->location,
                                                   "field access on unsupported type",
                                                   expr->data.field_access.field_name);
                result = analyzer->type_i32;
            }
            break;
        }

        case EXPR_IF: {
            SemanticType *tt;
            SemanticType *et;
            (void)analyze_expression(analyzer, expr->data.if_expr.condition, analyzer->type_bool);
            tt = analyze_expression(analyzer, expr->data.if_expr.then_expr, expected_type);
            et = analyze_expression(analyzer, expr->data.if_expr.else_expr,
                                    (tt->kind != SEM_TYPE_COMPTIME_INT) ? tt : expected_type);
            result = (tt->kind == SEM_TYPE_COMPTIME_INT) ? et : tt;
            break;
        }

        case EXPR_STRUCT_INITIALIZER: {
            SemanticType *stype;
            FieldInitializer *init;

            if (expr->data.struct_init.type_expr != NULL) {
                stype = resolve_type_expression(analyzer, expr->data.struct_init.type_expr);
            } else {
                stype = expected_type;
            }

            if (stype == NULL || stype->kind != SEM_TYPE_STRUCT) {
                diagnostic_report_error(analyzer->diagnostics, expr->location,
                                        "struct initializer requires a struct type");
                result = analyzer->type_i32;
            } else {
                for (init = expr->data.struct_init.first_field; init != NULL; init = init->next) {
                    SemanticStructField *field = find_struct_field(stype, init->field_name);
                    if (field == NULL) {
                        diagnostic_report_error_with_slice(analyzer->diagnostics, init->location,
                                                           "unknown field in struct initializer",
                                                           init->field_name);
                    } else {
                        (void)analyze_expression(analyzer, init->value, field->field_type);
                    }
                }
                result = stype;
            }
            break;
        }

        case EXPR_ARRAY_INITIALIZER: {
            SemanticType *atype;
            ExpressionListItem *item;

            if (expr->data.array_init.type_expr != NULL) {
                atype = resolve_type_expression(analyzer, expr->data.array_init.type_expr);
            } else {
                atype = expected_type;
            }

            if (atype != NULL && atype->kind == SEM_TYPE_ARRAY) {
                for (item = expr->data.array_init.first_elem; item != NULL; item = item->next) {
                    (void)analyze_expression(analyzer, item->expression, atype->data.array.element_type);
                }
                result = atype;
            } else {
                for (item = expr->data.array_init.first_elem; item != NULL; item = item->next) {
                    (void)analyze_expression(analyzer, item->expression, NULL);
                }
                result = (atype != NULL) ? atype : analyzer->type_i32;
            }
            break;
        }
    }

    expr->resolved_type = result;
    return result;
}

/* --------------------------------------------------------------------------
 * Statement analysis
 * -------------------------------------------------------------------------- */

static void analyze_statement(SemanticAnalyzer *analyzer, Statement *stmt) {
    if (stmt == NULL) {
        return;
    }

    switch (stmt->kind) {
        case STMT_BLOCK: {
            Statement *curr;
            push_scope(analyzer);
            for (curr = stmt->data.block.first_stmt; curr != NULL; curr = curr->next) {
                analyze_statement(analyzer, curr);
            }
            pop_scope(analyzer);
            break;
        }

        case STMT_VARIABLE_DECL: {
            SemanticType *declared_type = NULL;
            SemanticType *init_type;
            SymbolEntry *sym;

            if (stmt->data.var_decl.type_expr != NULL) {
                declared_type = resolve_type_expression(analyzer, stmt->data.var_decl.type_expr);
            }
            init_type = analyze_expression(analyzer, stmt->data.var_decl.initializer, declared_type);
            if (declared_type == NULL) {
                declared_type = (init_type->kind == SEM_TYPE_COMPTIME_INT) ? analyzer->type_i32 : init_type;
            }

            sym = define_symbol(analyzer,
                                SYMBOL_LOCAL_VARIABLE,
                                stmt->data.var_decl.name,
                                declared_type,
                                stmt->data.var_decl.is_const,
                                BOOL_FALSE,
                                LINKAGE_INTERNAL,
                                stmt->location);
            sym->stack_offset = allocate_local_storage(analyzer, declared_type);
            if (stmt->data.var_decl.is_const) {
                int32_t_c89 cval;
                if (evaluate_constant_int(analyzer, stmt->data.var_decl.initializer, &cval)) {
                    sym->has_const_int_value = BOOL_TRUE;
                    sym->const_int_value = cval;
                }
            }
            stmt->data.var_decl.resolved_symbol = sym;
            break;
        }

        case STMT_ASSIGNMENT: {
            if (stmt->data.assignment.op == ASSIGN_SIMPLE &&
                stmt->data.assignment.target->kind == EXPR_IDENTIFIER &&
                string_slice_equals_cstr(stmt->data.assignment.target->data.identifier.name, "_")) {
                (void)analyze_expression(analyzer, stmt->data.assignment.value, NULL);
                break;
            }
            {
                SemanticType *target_type = analyze_expression(analyzer, stmt->data.assignment.target, NULL);
                (void)analyze_expression(analyzer, stmt->data.assignment.value, target_type);
                if (stmt->data.assignment.target->kind == EXPR_IDENTIFIER) {
                    SymbolEntry *sym = stmt->data.assignment.target->data.identifier.resolved_symbol;
                    if (sym != NULL && sym->is_const) {
                        diagnostic_report_error_with_slice(analyzer->diagnostics, stmt->location,
                                                           "cannot assign to constant",
                                                           sym->name);
                    }
                }
            }
            break;
        }

        case STMT_EXPRESSION:
            (void)analyze_expression(analyzer, stmt->data.expr_stmt.expression, NULL);
            break;

        case STMT_IF:
            (void)analyze_expression(analyzer, stmt->data.if_stmt.condition, analyzer->type_bool);
            analyze_statement(analyzer, stmt->data.if_stmt.then_branch);
            if (stmt->data.if_stmt.else_branch != NULL) {
                analyze_statement(analyzer, stmt->data.if_stmt.else_branch);
            }
            break;

        case STMT_WHILE:
            (void)analyze_expression(analyzer, stmt->data.while_stmt.condition, analyzer->type_bool);
            analyzer->loop_depth += 1U;
            analyze_statement(analyzer, stmt->data.while_stmt.body);
            if (stmt->data.while_stmt.continue_stmt != NULL) {
                analyze_statement(analyzer, stmt->data.while_stmt.continue_stmt);
            }
            analyzer->loop_depth -= 1U;
            break;

        case STMT_RETURN:
            if (stmt->data.return_stmt.value != NULL) {
                (void)analyze_expression(analyzer, stmt->data.return_stmt.value,
                                         analyzer->current_return_type);
            }
            break;

        case STMT_BREAK:
        case STMT_CONTINUE:
            if (analyzer->loop_depth == 0U) {
                diagnostic_report_error(analyzer->diagnostics, stmt->location,
                                        "break/continue statement outside of loop");
            }
            break;

        case STMT_DEFER:
            analyze_statement(analyzer, stmt->data.defer_stmt.deferred_stmt);
            break;
    }
}

/* --------------------------------------------------------------------------
 * Translation unit analysis (two-pass)
 * -------------------------------------------------------------------------- */

void semantic_analyzer_analyze_unit(SemanticAnalyzer *analyzer,
                                    TranslationUnit *unit) {
    Declaration *decl;

    /* Pass 1a: Register top-level type aliases first */
    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_TYPE_ALIAS) {
            SemanticType *type = resolve_type_expression(analyzer, decl->data.type_alias.aliased_type);
            decl->resolved_symbol = define_symbol(analyzer,
                                                  SYMBOL_TYPE,
                                                  decl->name,
                                                  type,
                                                  BOOL_TRUE,
                                                  decl->is_public,
                                                  decl->linkage,
                                                  decl->location);
        }
    }

    /* Pass 1b: Register top-level functions and global variables */
    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_FUNCTION) {
            SemanticType *fn_type;
            ParameterDecl *param;
            SemanticParamType *ptail = NULL;

            fn_type = (SemanticType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticType));
            fn_type->kind = SEM_TYPE_FUNCTION;
            fn_type->size_bytes = 4U;
            fn_type->align_bytes = 4U;

            for (param = decl->data.function.first_param; param != NULL; param = param->next) {
                SemanticParamType *pnode;
                SemanticType *ptype = resolve_type_expression(analyzer, param->type_expr);

                pnode = (SemanticParamType *)memory_arena_allocate_zeroed(analyzer->arena,
                                                                          sizeof(SemanticParamType));
                pnode->param_type = ptype;
                if (ptail == NULL) {
                    fn_type->data.function.first_param = pnode;
                } else {
                    ptail->next = pnode;
                }
                ptail = pnode;
                fn_type->data.function.param_count += 1U;
            }
            fn_type->data.function.return_type =
                resolve_type_expression(analyzer, decl->data.function.return_type);

            decl->resolved_symbol = define_symbol(analyzer,
                                                  SYMBOL_FUNCTION,
                                                  decl->name,
                                                  fn_type,
                                                  BOOL_TRUE,
                                                  decl->is_public,
                                                  decl->linkage,
                                                  decl->location);
        } else if (decl->kind == DECL_VARIABLE) {
            SemanticType *vtype = NULL;
            SemanticType *itype = NULL;
            SymbolEntry *sym;

            if (decl->data.variable.type_expr != NULL) {
                vtype = resolve_type_expression(analyzer, decl->data.variable.type_expr);
            }
            if (decl->data.variable.initializer != NULL) {
                itype = analyze_expression(analyzer, decl->data.variable.initializer, vtype);
            }
            if (vtype == NULL) {
                vtype = (itype != NULL && itype->kind != SEM_TYPE_COMPTIME_INT) ? itype : analyzer->type_i32;
            }

            sym = define_symbol(analyzer,
                                SYMBOL_GLOBAL_VARIABLE,
                                decl->name,
                                vtype,
                                decl->data.variable.is_const,
                                decl->is_public,
                                decl->linkage,
                                decl->location);
            if (decl->data.variable.is_const && decl->data.variable.initializer != NULL) {
                int32_t_c89 cval;
                if (evaluate_constant_int(analyzer, decl->data.variable.initializer, &cval)) {
                    sym->has_const_int_value = BOOL_TRUE;
                    sym->const_int_value = cval;
                }
            }
            decl->resolved_symbol = sym;
        }
    }

    /* Pass 2: Analyze function bodies */
    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_FUNCTION && decl->data.function.body != NULL) {
            ParameterDecl *param;
            uint32_t_c89 pindex = 0U;

            analyzer->current_return_type = decl->resolved_symbol->type->data.function.return_type;
            analyzer->current_local_bytes = 0;
            analyzer->loop_depth = 0U;

            push_scope(analyzer);

            for (param = decl->data.function.first_param; param != NULL; param = param->next) {
                SemanticType *ptype = param->type_expr->resolved_type;
                SymbolEntry *psym = define_symbol(analyzer,
                                                  SYMBOL_PARAMETER,
                                                  param->name,
                                                  ptype,
                                                  BOOL_TRUE,
                                                  BOOL_FALSE,
                                                  LINKAGE_INTERNAL,
                                                  param->location);
                psym->param_index = pindex;
                psym->stack_offset = allocate_local_storage(analyzer, ptype);
                param->resolved_symbol = psym;
                pindex += 1U;
            }

            analyze_statement(analyzer, decl->data.function.body);
            pop_scope(analyzer);

            decl->data.function.local_frame_bytes =
                (int32_t_c89)align_up_u32((uint32_t_c89)analyzer->current_local_bytes, 16U);
        }
    }
}
