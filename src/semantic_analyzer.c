#include "semantic_analyzer.h"
#include "ast_clone.h"
#include "lexer.h"
#include "parser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --------------------------------------------------------------------------
 * Forward declarations
 * -------------------------------------------------------------------------- */

static SemanticType *lookup_builtin_type(SemanticAnalyzer *analyzer, StringSlice name);
static SemanticType *resolve_type_expression(SemanticAnalyzer *analyzer,
                                             TypeExpression *type_expr);
static SemanticType *analyze_expression(SemanticAnalyzer *analyzer,
                                        Expression *expr,
                                        SemanticType *expected_type);
static void analyze_statement(SemanticAnalyzer *analyzer, Statement *stmt);
static void analyze_function_body(SemanticAnalyzer *analyzer, Declaration *decl);
static void register_struct_methods(SemanticAnalyzer *analyzer,
                                    StringSlice struct_name,
                                    TypeExpression *type_expr,
                                    SemanticType *struct_type);
static SemanticType *instantiate_generic_type(SemanticAnalyzer *analyzer,
                                              SymbolEntry *gen_sym,
                                              ExpressionListItem *args,
                                              SourceLocation loc);
static SymbolEntry *instantiate_generic_function(SemanticAnalyzer *analyzer,
                                                 SymbolEntry *gen_sym,
                                                 ExpressionListItem *args,
                                                 uint32_t_c89 *out_comptime_mask,
                                                 SourceLocation loc);

/* --------------------------------------------------------------------------
 * Utilities
 * -------------------------------------------------------------------------- */

static uint32_t_c89 align_up_u32(uint32_t_c89 value, uint32_t_c89 alignment) {
    if (alignment <= 1U) {
        return value;
    }
    return (value + alignment - 1U) & ~(alignment - 1U);
}

static void queue_extra_declaration(SemanticAnalyzer *analyzer, Declaration *decl) {
    decl->next = NULL;
    if (analyzer->first_extra_decl == NULL) {
        analyzer->first_extra_decl = decl;
    } else {
        analyzer->last_extra_decl->next = decl;
    }
    analyzer->last_extra_decl = decl;
}

static uint32_t_c89 intern_error_code(SemanticAnalyzer *analyzer, StringSlice name) {
    ErrorNameEntry *entry;

    for (entry = analyzer->first_error_name; entry != NULL; entry = entry->next) {
        if (string_slice_equals(entry->name, name)) {
            return entry->code;
        }
    }
    entry = (ErrorNameEntry *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(ErrorNameEntry));
    entry->name = name;
    entry->code = analyzer->next_error_code;
    analyzer->next_error_code += 1U;
    entry->next = analyzer->first_error_name;
    analyzer->first_error_name = entry;
    return entry->code;
}

static SemanticType *make_integer_type(MemoryArena *arena,
                                       uint32_t_c89 bit_width,
                                       bool_c89 is_signed) {
    SemanticType *type;
    uint32_t_c89 bytes = (bit_width + 7U) / 8U;

    type = (SemanticType *)memory_arena_allocate_zeroed(arena, sizeof(SemanticType));
    type->kind = SEM_TYPE_INTEGER;
    type->size_bytes = bytes;
    type->align_bytes = (bytes > 4U) ? 4U : bytes;
    type->data.integer.bit_width = bit_width;
    type->data.integer.is_signed = is_signed;
    return type;
}

static SemanticType *make_float_type(MemoryArena *arena, uint32_t_c89 bit_width) {
    SemanticType *type;
    uint32_t_c89 bytes = (bit_width == 80U) ? 16U : (bit_width / 8U);

    type = (SemanticType *)memory_arena_allocate_zeroed(arena, sizeof(SemanticType));
    type->kind = SEM_TYPE_FLOAT;
    type->size_bytes = bytes;
    type->align_bytes = (bytes > 4U) ? 4U : bytes;
    type->data.float_type.bit_width = bit_width;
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

static SemanticType *make_slice_type(MemoryArena *arena,
                                     bool_c89 is_const,
                                     SemanticType *element_type) {
    SemanticType *type;

    type = (SemanticType *)memory_arena_allocate_zeroed(arena, sizeof(SemanticType));
    type->kind = SEM_TYPE_SLICE;
    type->size_bytes = 8U;
    type->align_bytes = 4U;
    type->data.slice.is_const = is_const;
    type->data.slice.element_type = element_type;
    return type;
}

static SemanticType *make_optional_type(MemoryArena *arena, SemanticType *child_type) {
    SemanticType *type;

    type = (SemanticType *)memory_arena_allocate_zeroed(arena, sizeof(SemanticType));
    type->kind = SEM_TYPE_OPTIONAL;
    type->data.optional_type.child_type = child_type;
    if (child_type->kind == SEM_TYPE_POINTER) {
        type->data.optional_type.is_null_pointer_opt = BOOL_TRUE;
        type->size_bytes = 4U;
        type->align_bytes = 4U;
        type->data.optional_type.flag_offset = 0U;
    } else if (child_type->kind == SEM_TYPE_SLICE ||
               (child_type->kind == SEM_TYPE_INTEGER && child_type->data.integer.bit_width == 64U)) {
        type->data.optional_type.is_null_pointer_opt = BOOL_FALSE;
        type->size_bytes = 12U;
        type->align_bytes = 4U;
        type->data.optional_type.flag_offset = 8U;
    } else {
        type->data.optional_type.is_null_pointer_opt = BOOL_FALSE;
        type->size_bytes = 8U;
        type->align_bytes = 4U;
        type->data.optional_type.flag_offset = 4U;
    }
    return type;
}

static SemanticType *make_error_union_type(MemoryArena *arena,
                                           SemanticType *error_set_type,
                                           SemanticType *payload_type) {
    SemanticType *type;
    uint32_t_c89 payload_sz = (payload_type != NULL && payload_type->size_bytes > 4U)
                                  ? payload_type->size_bytes
                                  : 4U;

    type = (SemanticType *)memory_arena_allocate_zeroed(arena, sizeof(SemanticType));
    type->kind = SEM_TYPE_ERROR_UNION;
    type->size_bytes = payload_sz + 4U;
    type->align_bytes = 4U;
    type->data.error_union.error_set_type = error_set_type;
    type->data.error_union.payload_type = payload_type;
    type->data.error_union.error_code_offset = payload_sz;
    return type;
}

static StringSlice mangle_two_names(MemoryArena *arena,
                                    StringSlice prefix,
                                    StringSlice suffix) {
    size_t total_len = prefix.length + 2U + suffix.length;
    char *buf = (char *)memory_arena_allocate(arena, total_len + 1U);
    StringSlice result;

    memcpy(buf, prefix.data, prefix.length);
    buf[prefix.length] = '_';
    buf[prefix.length + 1U] = '_';
    memcpy(buf + prefix.length + 2U, suffix.data, suffix.length);
    buf[total_len] = '\0';

    result.data = buf;
    result.length = total_len;
    return result;
}

static StringSlice format_prefixed_name(MemoryArena *arena,
                                        const char *prefix_cstr,
                                        StringSlice name) {
    size_t plen = strlen(prefix_cstr);
    size_t total_len = plen + name.length;
    char *buf = (char *)memory_arena_allocate(arena, total_len + 1U);
    StringSlice result;

    memcpy(buf, prefix_cstr, plen);
    memcpy(buf + plen, name.data, name.length);
    buf[total_len] = '\0';
    result.data = buf;
    result.length = total_len;
    return result;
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
    if (analyzer->current_container_type != NULL &&
        analyzer->current_container_type->kind == SEM_TYPE_STRUCT) {
        SemanticMethodEntry *mentry;
        for (mentry = analyzer->current_container_type->data.struct_type.first_method;
             mentry != NULL; mentry = mentry->next) {
            if (string_slice_equals(mentry->name, name)) {
                return mentry->function_symbol;
            }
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
    entry->emitted_name = name;
    entry->type = type;
    entry->is_const = is_const;
    entry->is_public = is_public;
    entry->linkage = linkage;
    entry->location = loc;
    entry->defining_scope = analyzer->current_scope;
    entry->next_in_scope = analyzer->current_scope->first_symbol;
    analyzer->current_scope->first_symbol = entry;
    return entry;
}

static int32_t_c89 allocate_local_storage_aligned(SemanticAnalyzer *analyzer,
                                                  SemanticType *type,
                                                  uint32_t_c89 explicit_align) {
    uint32_t_c89 size = (type->size_bytes < 4U) ? 4U : type->size_bytes;
    uint32_t_c89 align = (type->align_bytes < 4U) ? 4U : type->align_bytes;
    int32_t_c89 offset;

    if (explicit_align > align) {
        align = explicit_align;
    }
    analyzer->current_local_bytes =
        (int32_t_c89)align_up_u32((uint32_t_c89)analyzer->current_local_bytes, align);
    offset = analyzer->current_local_bytes;
    analyzer->current_local_bytes += (int32_t_c89)size;
    return offset;
}

static int32_t_c89 allocate_local_storage(SemanticAnalyzer *analyzer, SemanticType *type) {
    return allocate_local_storage_aligned(analyzer, type, 0U);
}

static int32_t_c89 allocate_raw_word(SemanticAnalyzer *analyzer) {
    return allocate_local_storage(analyzer, analyzer->type_i32);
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
    analyzer->next_error_code = 1U;
    analyzer->next_module_id = 1U;
    analyzer->next_generic_id = 1U;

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
    analyzer->type_i64 = make_integer_type(arena, 64U, BOOL_TRUE);
    analyzer->type_u64 = make_integer_type(arena, 64U, BOOL_FALSE);
    analyzer->type_f16 = make_float_type(arena, 16U);
    analyzer->type_f32 = make_float_type(arena, 32U);
    analyzer->type_f64 = make_float_type(arena, 64U);
    analyzer->type_f80 = make_float_type(arena, 80U);
    analyzer->type_f128 = make_float_type(arena, 128U);

    analyzer->type_comptime_int = (SemanticType *)memory_arena_allocate_zeroed(arena, sizeof(SemanticType));
    analyzer->type_comptime_int->kind = SEM_TYPE_COMPTIME_INT;
    analyzer->type_comptime_int->size_bytes = 4U;
    analyzer->type_comptime_int->align_bytes = 4U;

    analyzer->type_comptime_float = (SemanticType *)memory_arena_allocate_zeroed(arena, sizeof(SemanticType));
    analyzer->type_comptime_float->kind = SEM_TYPE_COMPTIME_FLOAT;
    analyzer->type_comptime_float->size_bytes = 8U;
    analyzer->type_comptime_float->align_bytes = 4U;

    analyzer->type_type = (SemanticType *)memory_arena_allocate_zeroed(arena, sizeof(SemanticType));
    analyzer->type_type->kind = SEM_TYPE_TYPE;
    analyzer->type_type->size_bytes = 0U;
    analyzer->type_type->align_bytes = 1U;

    analyzer->type_error_set = (SemanticType *)memory_arena_allocate_zeroed(arena, sizeof(SemanticType));
    analyzer->type_error_set->kind = SEM_TYPE_ERROR_SET;
    analyzer->type_error_set->size_bytes = 4U;
    analyzer->type_error_set->align_bytes = 4U;

    analyzer->type_c_string = make_pointer_type(arena, POINTER_MANY, BOOL_TRUE,
                                                BOOL_TRUE, analyzer->type_u8);

    analyzer->global_scope = push_scope(analyzer);
}

/* --------------------------------------------------------------------------
 * Comptime AST interpreter (values, pointers, slices, structs, arrays, loops)
 * -------------------------------------------------------------------------- */

typedef enum ComptimeValKind {
    CT_VAL_INT = 0,
    CT_VAL_PTR,
    CT_VAL_ARRAY,
    CT_VAL_SLICE,
    CT_VAL_STRUCT
} ComptimeValKind;

typedef struct ComptimeVal ComptimeVal;

typedef struct ComptimeStructFieldVal {
    StringSlice name;
    ComptimeVal *val;
} ComptimeStructFieldVal;

struct ComptimeVal {
    ComptimeValKind kind;
    int32_t_c89 int_val;
    ComptimeVal *pointee;
    ComptimeVal **elements;
    uint32_t_c89 length;
    ComptimeStructFieldVal *fields;
    uint32_t_c89 field_count;
};

typedef struct ComptimeVarSlot {
    StringSlice name;
    ComptimeVal *cell;
    struct ComptimeVarSlot *next;
} ComptimeVarSlot;

typedef struct ComptimeEvalState {
    SemanticAnalyzer *analyzer;
    ComptimeVarSlot *vars;
    uint32_t_c89 step_count;
    uint32_t_c89 call_depth;
    bool_c89 has_returned;
    bool_c89 has_broken;
    bool_c89 has_continued;
    ComptimeVal *return_value;
} ComptimeEvalState;

static ComptimeVal *ct_eval_val(ComptimeEvalState *ct, Expression *expr);
static ComptimeVal *ct_eval_lvalue(ComptimeEvalState *ct, Expression *expr);
static bool_c89 ct_eval_stmt(ComptimeEvalState *ct, Statement *stmt);

static ComptimeVal *ct_make_int(ComptimeEvalState *ct, int32_t_c89 v) {
    ComptimeVal *val = (ComptimeVal *)memory_arena_allocate_zeroed(ct->analyzer->arena, sizeof(ComptimeVal));
    val->kind = CT_VAL_INT;
    val->int_val = v;
    return val;
}

static ComptimeVal *ct_make_ptr(ComptimeEvalState *ct, ComptimeVal *pointee) {
    ComptimeVal *val = (ComptimeVal *)memory_arena_allocate_zeroed(ct->analyzer->arena, sizeof(ComptimeVal));
    val->kind = CT_VAL_PTR;
    val->pointee = pointee;
    return val;
}

static ComptimeVal *ct_clone_val(ComptimeEvalState *ct, const ComptimeVal *src) {
    ComptimeVal *dst;
    uint32_t_c89 i;
    if (src == NULL) {
        return ct_make_int(ct, 0);
    }
    dst = (ComptimeVal *)memory_arena_allocate_zeroed(ct->analyzer->arena, sizeof(ComptimeVal));
    dst->kind = src->kind;
    dst->int_val = src->int_val;
    dst->pointee = src->pointee;
    dst->length = src->length;
    dst->field_count = src->field_count;
    if (src->kind == CT_VAL_ARRAY && src->length > 0U) {
        dst->elements = (ComptimeVal **)memory_arena_allocate_zeroed(
            ct->analyzer->arena, sizeof(ComptimeVal *) * src->length);
        for (i = 0U; i < src->length; i += 1U) {
            dst->elements[i] = ct_clone_val(ct, src->elements[i]);
        }
    } else if (src->kind == CT_VAL_SLICE) {
        dst->elements = src->elements;
    } else if (src->kind == CT_VAL_STRUCT && src->field_count > 0U) {
        dst->fields = (ComptimeStructFieldVal *)memory_arena_allocate_zeroed(
            ct->analyzer->arena, sizeof(ComptimeStructFieldVal) * src->field_count);
        for (i = 0U; i < src->field_count; i += 1U) {
            dst->fields[i].name = src->fields[i].name;
            dst->fields[i].val = ct_clone_val(ct, src->fields[i].val);
        }
    }
    return dst;
}

static void ct_assign_cell(ComptimeEvalState *ct, ComptimeVal *dst, const ComptimeVal *src) {
    ComptimeVal *copied = ct_clone_val(ct, src);
    *dst = *copied;
}

static ComptimeVarSlot *ct_find_var(ComptimeEvalState *ct, StringSlice name) {
    ComptimeVarSlot *v;
    for (v = ct->vars; v != NULL; v = v->next) {
        if (string_slice_equals(v->name, name)) {
            return v;
        }
    }
    return NULL;
}

static void ct_bind_var(ComptimeEvalState *ct, StringSlice name, ComptimeVal *val) {
    ComptimeVarSlot *slot;
    slot = (ComptimeVarSlot *)memory_arena_allocate_zeroed(ct->analyzer->arena, sizeof(ComptimeVarSlot));
    slot->name = name;
    slot->cell = ct_clone_val(ct, val);
    slot->next = ct->vars;
    ct->vars = slot;
}

static void ct_bind_cell_ref(ComptimeEvalState *ct, StringSlice name, ComptimeVal *cell) {
    ComptimeVarSlot *slot;
    slot = (ComptimeVarSlot *)memory_arena_allocate_zeroed(ct->analyzer->arena, sizeof(ComptimeVarSlot));
    slot->name = name;
    slot->cell = cell;
    slot->next = ct->vars;
    ct->vars = slot;
}

static ComptimeVal *ct_find_struct_field(ComptimeVal *agg, StringSlice field_name) {
    uint32_t_c89 i;
    if (agg == NULL) return NULL;
    if (agg->kind == CT_VAL_PTR && agg->pointee != NULL) {
        agg = agg->pointee;
    }
    if (agg->kind != CT_VAL_STRUCT) return NULL;
    for (i = 0U; i < agg->field_count; i += 1U) {
        if (string_slice_equals(agg->fields[i].name, field_name)) {
            return agg->fields[i].val;
        }
    }
    return NULL;
}

static ComptimeVal *ct_eval_lvalue(ComptimeEvalState *ct, Expression *expr) {
    if (expr == NULL) return NULL;
    if (expr->kind == EXPR_IDENTIFIER) {
        ComptimeVarSlot *slot = ct_find_var(ct, expr->data.identifier.name);
        return (slot != NULL) ? slot->cell : NULL;
    }
    if (expr->kind == EXPR_DEREFERENCE) {
        ComptimeVal *pv = ct_eval_val(ct, expr->data.dereference.operand);
        if (pv != NULL && pv->kind == CT_VAL_PTR) {
            return pv->pointee;
        }
        return NULL;
    }
    if (expr->kind == EXPR_INDEX) {
        ComptimeVal *base = ct_eval_lvalue(ct, expr->data.index_access.base);
        ComptimeVal *idx;
        if (base == NULL) {
            base = ct_eval_val(ct, expr->data.index_access.base);
        }
        if (base != NULL && base->kind == CT_VAL_PTR && base->pointee != NULL) {
            base = base->pointee;
        }
        idx = ct_eval_val(ct, expr->data.index_access.index);
        if (base != NULL && (base->kind == CT_VAL_ARRAY || base->kind == CT_VAL_SLICE) &&
            idx != NULL && idx->kind == CT_VAL_INT &&
            idx->int_val >= 0 && (uint32_t_c89)idx->int_val < base->length) {
            return base->elements[(uint32_t_c89)idx->int_val];
        }
        return NULL;
    }
    if (expr->kind == EXPR_FIELD_ACCESS) {
        ComptimeVal *base = ct_eval_lvalue(ct, expr->data.field_access.base);
        if (base == NULL) {
            base = ct_eval_val(ct, expr->data.field_access.base);
        }
        return ct_find_struct_field(base, expr->data.field_access.field_name);
    }
    return NULL;
}

static ComptimeVal *ct_eval_val(ComptimeEvalState *ct, Expression *expr) {
    if (expr == NULL) {
        return ct_make_int(ct, 0);
    }
    ct->step_count += 1U;
    if (ct->step_count > 20000U) {
        diagnostic_report_error(ct->analyzer->diagnostics, expr->location,
                                "comptime evaluation exceeded step limit");
        return NULL;
    }

    switch (expr->kind) {
        case EXPR_INTEGER_LITERAL:
            return ct_make_int(ct, (int32_t_c89)expr->data.integer_literal.value_lo);
        case EXPR_CHARACTER_LITERAL:
            return ct_make_int(ct, (int32_t_c89)expr->data.character_literal.value);
        case EXPR_BOOLEAN_LITERAL:
            return ct_make_int(ct, expr->data.boolean_literal.value ? 1 : 0);
        case EXPR_STRING_LITERAL: {
            ComptimeVal *sv = (ComptimeVal *)memory_arena_allocate_zeroed(ct->analyzer->arena, sizeof(ComptimeVal));
            size_t len = expr->data.string_literal.length;
            size_t i;
            sv->kind = CT_VAL_SLICE;
            sv->length = (uint32_t_c89)len;
            if (len > 0U) {
                sv->elements = (ComptimeVal **)memory_arena_allocate_zeroed(
                    ct->analyzer->arena, sizeof(ComptimeVal *) * len);
                for (i = 0U; i < len; i += 1U) {
                    sv->elements[i] = ct_make_int(ct, (int32_t_c89)(unsigned char)expr->data.string_literal.bytes[i]);
                }
            }
            return sv;
        }
        case EXPR_ARRAY_INITIALIZER: {
            ComptimeVal *av = (ComptimeVal *)memory_arena_allocate_zeroed(ct->analyzer->arena, sizeof(ComptimeVal));
            ExpressionListItem *item;
            uint32_t_c89 idx = 0U;
            av->kind = CT_VAL_ARRAY;
            av->length = expr->data.array_init.elem_count;
            if (av->length > 0U) {
                av->elements = (ComptimeVal **)memory_arena_allocate_zeroed(
                    ct->analyzer->arena, sizeof(ComptimeVal *) * av->length);
                for (item = expr->data.array_init.first_elem; item != NULL && idx < av->length; item = item->next, idx += 1U) {
                    ComptimeVal *ev = ct_eval_val(ct, item->expression);
                    if (ev == NULL) return NULL;
                    av->elements[idx] = ct_clone_val(ct, ev);
                }
            }
            return av;
        }
        case EXPR_STRUCT_INITIALIZER: {
            ComptimeVal *sv = (ComptimeVal *)memory_arena_allocate_zeroed(ct->analyzer->arena, sizeof(ComptimeVal));
            FieldInitializer *fi;
            uint32_t_c89 idx = 0U;
            sv->kind = CT_VAL_STRUCT;
            sv->field_count = expr->data.struct_init.field_count;
            if (sv->field_count > 0U) {
                sv->fields = (ComptimeStructFieldVal *)memory_arena_allocate_zeroed(
                    ct->analyzer->arena, sizeof(ComptimeStructFieldVal) * sv->field_count);
                for (fi = expr->data.struct_init.first_field; fi != NULL && idx < sv->field_count; fi = fi->next, idx += 1U) {
                    ComptimeVal *fv = ct_eval_val(ct, fi->value);
                    if (fv == NULL) return NULL;
                    sv->fields[idx].name = fi->field_name;
                    sv->fields[idx].val = ct_clone_val(ct, fv);
                }
            }
            return sv;
        }
        case EXPR_IDENTIFIER: {
            ComptimeVarSlot *slot = ct_find_var(ct, expr->data.identifier.name);
            if (slot != NULL) {
                return slot->cell;
            }
            {
                SymbolEntry *sym = lookup_symbol(ct->analyzer, expr->data.identifier.name);
                if (sym != NULL && sym->has_const_int_value) {
                    return ct_make_int(ct, sym->const_int_value);
                }
            }
            return NULL;
        }
        case EXPR_DEREFERENCE: {
            ComptimeVal *pv = ct_eval_val(ct, expr->data.dereference.operand);
            if (pv != NULL && pv->kind == CT_VAL_PTR && pv->pointee != NULL) {
                return pv->pointee;
            }
            return NULL;
        }
        case EXPR_INDEX: {
            ComptimeVal *cell = ct_eval_lvalue(ct, expr);
            return cell;
        }
        case EXPR_SLICE: {
            ComptimeVal *base = ct_eval_lvalue(ct, expr->data.slice_expr.base);
            ComptimeVal *sv;
            int32_t_c89 start_i = 0;
            int32_t_c89 end_i;
            if (base == NULL) {
                base = ct_eval_val(ct, expr->data.slice_expr.base);
            }
            if (base != NULL && base->kind == CT_VAL_PTR && base->pointee != NULL) {
                base = base->pointee;
            }
            if (base == NULL || (base->kind != CT_VAL_ARRAY && base->kind != CT_VAL_SLICE)) {
                return NULL;
            }
            if (expr->data.slice_expr.start_expr != NULL) {
                ComptimeVal *stv = ct_eval_val(ct, expr->data.slice_expr.start_expr);
                if (stv == NULL || stv->kind != CT_VAL_INT) return NULL;
                start_i = stv->int_val;
            }
            end_i = (int32_t_c89)base->length;
            if (expr->data.slice_expr.end_expr != NULL) {
                ComptimeVal *env = ct_eval_val(ct, expr->data.slice_expr.end_expr);
                if (env == NULL || env->kind != CT_VAL_INT) return NULL;
                end_i = env->int_val;
            }
            if (start_i < 0 || end_i < start_i || (uint32_t_c89)end_i > base->length) {
                return NULL;
            }
            sv = (ComptimeVal *)memory_arena_allocate_zeroed(ct->analyzer->arena, sizeof(ComptimeVal));
            sv->kind = CT_VAL_SLICE;
            sv->length = (uint32_t_c89)(end_i - start_i);
            sv->elements = (sv->length > 0U) ? (base->elements + (uint32_t_c89)start_i) : NULL;
            return sv;
        }
        case EXPR_FIELD_ACCESS: {
            ComptimeVal *base = ct_eval_lvalue(ct, expr->data.field_access.base);
            if (base == NULL) {
                base = ct_eval_val(ct, expr->data.field_access.base);
            }
            if (base != NULL && base->kind == CT_VAL_PTR && base->pointee != NULL) {
                base = base->pointee;
            }
            if (base == NULL) return NULL;
            if ((base->kind == CT_VAL_ARRAY || base->kind == CT_VAL_SLICE) &&
                string_slice_equals_cstr(expr->data.field_access.field_name, "len")) {
                return ct_make_int(ct, (int32_t_c89)base->length);
            }
            if (base->kind == CT_VAL_STRUCT) {
                return ct_find_struct_field(base, expr->data.field_access.field_name);
            }
            return NULL;
        }
        case EXPR_UNARY: {
            ComptimeVal *v;
            if (expr->data.unary.op == UNARY_ADDRESS_OF) {
                ComptimeVal *cell = ct_eval_lvalue(ct, expr->data.unary.operand);
                if (cell == NULL) return NULL;
                return ct_make_ptr(ct, cell);
            }
            v = ct_eval_val(ct, expr->data.unary.operand);
            if (v == NULL || v->kind != CT_VAL_INT) return NULL;
            switch (expr->data.unary.op) {
                case UNARY_NEGATE:
                case UNARY_NEGATE_WRAP: return ct_make_int(ct, -v->int_val);
                case UNARY_BITWISE_NOT: return ct_make_int(ct, ~v->int_val);
                case UNARY_LOGICAL_NOT: return ct_make_int(ct, (v->int_val == 0) ? 1 : 0);
                default: return NULL;
            }
        }
        case EXPR_BINARY: {
            ComptimeVal *lv;
            ComptimeVal *rv;
            int32_t_c89 l, r;
            BinaryOperator op = expr->data.binary.op;
            lv = ct_eval_val(ct, expr->data.binary.left);
            if (lv == NULL || lv->kind != CT_VAL_INT) return NULL;
            l = lv->int_val;
            if (op == BINARY_LOGICAL_AND && l == 0) return ct_make_int(ct, 0);
            if (op == BINARY_LOGICAL_OR && l != 0)  return ct_make_int(ct, 1);
            rv = ct_eval_val(ct, expr->data.binary.right);
            if (rv == NULL || rv->kind != CT_VAL_INT) return NULL;
            r = rv->int_val;
            switch (op) {
                case BINARY_ADD:
                case BINARY_ADD_WRAP:      return ct_make_int(ct, l + r);
                case BINARY_SUBTRACT:
                case BINARY_SUBTRACT_WRAP: return ct_make_int(ct, l - r);
                case BINARY_MULTIPLY:
                case BINARY_MULTIPLY_WRAP: return ct_make_int(ct, l * r);
                case BINARY_DIVIDE:        if (r == 0) return NULL; return ct_make_int(ct, l / r);
                case BINARY_REMAINDER:     if (r == 0) return NULL; return ct_make_int(ct, l % r);
                case BINARY_BITWISE_AND:   return ct_make_int(ct, l & r);
                case BINARY_BITWISE_OR:    return ct_make_int(ct, l | r);
                case BINARY_BITWISE_XOR:   return ct_make_int(ct, l ^ r);
                case BINARY_SHIFT_LEFT:    return ct_make_int(ct, l << r);
                case BINARY_SHIFT_RIGHT:   return ct_make_int(ct, l >> r);
                case BINARY_EQUAL:         return ct_make_int(ct, (l == r) ? 1 : 0);
                case BINARY_NOT_EQUAL:     return ct_make_int(ct, (l != r) ? 1 : 0);
                case BINARY_LESS:          return ct_make_int(ct, (l < r)  ? 1 : 0);
                case BINARY_LESS_EQUAL:    return ct_make_int(ct, (l <= r) ? 1 : 0);
                case BINARY_GREATER:       return ct_make_int(ct, (l > r)  ? 1 : 0);
                case BINARY_GREATER_EQUAL: return ct_make_int(ct, (l >= r) ? 1 : 0);
                case BINARY_LOGICAL_AND:   return ct_make_int(ct, (l != 0 && r != 0) ? 1 : 0);
                case BINARY_LOGICAL_OR:    return ct_make_int(ct, (l != 0 || r != 0) ? 1 : 0);
                default: return NULL;
            }
        }
        case EXPR_IF: {
            ComptimeVal *cv = ct_eval_val(ct, expr->data.if_expr.condition);
            if (cv == NULL || cv->kind != CT_VAL_INT) return NULL;
            return ct_eval_val(ct, cv->int_val ? expr->data.if_expr.then_expr : expr->data.if_expr.else_expr);
        }
        case EXPR_CALL: {
            SymbolEntry *fsym = NULL;
            Declaration *fdecl = NULL;
            ComptimeVal *arg_vals[16];
            uint32_t_c89 argc = 0U;
            ExpressionListItem *ai;
            ParameterDecl *pi;
            ComptimeVarSlot *saved_vars;
            bool_c89 saved_ret;
            ComptimeVal *saved_rval;
            ComptimeVal *ret_result;

            if (ct->call_depth >= 64U) {
                diagnostic_report_error(ct->analyzer->diagnostics, expr->location,
                                        "comptime recursion depth exceeded");
                return NULL;
            }
            if (expr->data.call.callee->kind == EXPR_IDENTIFIER) {
                fsym = lookup_symbol(ct->analyzer, expr->data.call.callee->data.identifier.name);
            }
            if (fsym == NULL || fsym->kind != SYMBOL_FUNCTION || fsym->generic_decl == NULL ||
                fsym->generic_decl->data.function.body == NULL) {
                return NULL;
            }
            fdecl = fsym->generic_decl;
            for (ai = expr->data.call.first_arg; ai != NULL && argc < 16U; ai = ai->next) {
                arg_vals[argc] = ct_eval_val(ct, ai->expression);
                if (arg_vals[argc] == NULL) return NULL;
                argc += 1U;
            }

            saved_vars = ct->vars;
            saved_ret = ct->has_returned;
            saved_rval = ct->return_value;
            ct->vars = NULL;
            ct->has_returned = BOOL_FALSE;
            ct->return_value = ct_make_int(ct, 0);
            ct->call_depth += 1U;

            {
                uint32_t_c89 idx = 0U;
                for (pi = fdecl->data.function.first_param; pi != NULL && idx < argc; pi = pi->next, idx += 1U) {
                    ct_bind_var(ct, pi->name, arg_vals[idx]);
                }
            }
            if (!ct_eval_stmt(ct, fdecl->data.function.body)) {
                ct->call_depth -= 1U;
                ct->vars = saved_vars;
                ct->has_returned = saved_ret;
                ct->return_value = saved_rval;
                return NULL;
            }
            ret_result = ct->return_value;

            ct->call_depth -= 1U;
            ct->vars = saved_vars;
            ct->has_returned = saved_ret;
            ct->return_value = saved_rval;
            return ret_result;
        }
        case EXPR_COMPTIME:
            return ct_eval_val(ct, expr->data.unary.operand);
        default:
            return NULL;
    }
}

static bool_c89 ct_eval_expr(ComptimeEvalState *ct, Expression *expr, int32_t_c89 *out_val) {
    ComptimeVal *v = ct_eval_val(ct, expr);
    if (v == NULL || v->kind != CT_VAL_INT) {
        return BOOL_FALSE;
    }
    *out_val = v->int_val;
    return BOOL_TRUE;
}

static bool_c89 ct_eval_stmt(ComptimeEvalState *ct, Statement *stmt) {
    if (stmt == NULL) return BOOL_TRUE;
    ct->step_count += 1U;
    if (ct->step_count > 20000U) return BOOL_FALSE;

    switch (stmt->kind) {
        case STMT_BLOCK: {
            ComptimeVarSlot *saved = ct->vars;
            Statement *s;
            for (s = stmt->data.block.first_stmt; s != NULL; s = s->next) {
                if (!ct_eval_stmt(ct, s)) { ct->vars = saved; return BOOL_FALSE; }
                if (ct->has_returned || ct->has_broken || ct->has_continued) break;
            }
            ct->vars = saved;
            return BOOL_TRUE;
        }
        case STMT_VARIABLE_DECL: {
            ComptimeVal *v = ct_eval_val(ct, stmt->data.var_decl.initializer);
            if (v == NULL) return BOOL_FALSE;
            ct_bind_var(ct, stmt->data.var_decl.name, v);
            return BOOL_TRUE;
        }
        case STMT_ASSIGNMENT: {
            ComptimeVal *rhs = ct_eval_val(ct, stmt->data.assignment.value);
            ComptimeVal *cell = ct_eval_lvalue(ct, stmt->data.assignment.target);
            if (rhs == NULL || cell == NULL) return BOOL_FALSE;
            if (stmt->data.assignment.op == ASSIGN_SIMPLE) {
                ct_assign_cell(ct, cell, rhs);
                return BOOL_TRUE;
            }
            if (cell->kind != CT_VAL_INT || rhs->kind != CT_VAL_INT) return BOOL_FALSE;
            switch (stmt->data.assignment.op) {
                case ASSIGN_ADD:
                case ASSIGN_ADD_WRAP:      cell->int_val += rhs->int_val; break;
                case ASSIGN_SUBTRACT:
                case ASSIGN_SUBTRACT_WRAP: cell->int_val -= rhs->int_val; break;
                case ASSIGN_MULTIPLY:
                case ASSIGN_MULTIPLY_WRAP: cell->int_val *= rhs->int_val; break;
                case ASSIGN_DIVIDE:        if (rhs->int_val != 0) cell->int_val /= rhs->int_val; break;
                case ASSIGN_REMAINDER:     if (rhs->int_val != 0) cell->int_val %= rhs->int_val; break;
                default: break;
            }
            return BOOL_TRUE;
        }
        case STMT_IF: {
            int32_t_c89 c = 0;
            if (!ct_eval_expr(ct, stmt->data.if_stmt.condition, &c)) return BOOL_FALSE;
            if (c != 0) return ct_eval_stmt(ct, stmt->data.if_stmt.then_branch);
            if (stmt->data.if_stmt.else_branch != NULL) return ct_eval_stmt(ct, stmt->data.if_stmt.else_branch);
            return BOOL_TRUE;
        }
        case STMT_WHILE: {
            for (;;) {
                int32_t_c89 c = 0;
                if (!ct_eval_expr(ct, stmt->data.while_stmt.condition, &c)) return BOOL_FALSE;
                if (c == 0) break;
                if (!ct_eval_stmt(ct, stmt->data.while_stmt.body)) return BOOL_FALSE;
                if (ct->has_returned) break;
                if (ct->has_broken) { ct->has_broken = BOOL_FALSE; break; }
                ct->has_continued = BOOL_FALSE;
                if (stmt->data.while_stmt.continue_stmt != NULL) {
                    if (!ct_eval_stmt(ct, stmt->data.while_stmt.continue_stmt)) return BOOL_FALSE;
                }
            }
            return BOOL_TRUE;
        }
        case STMT_FOR: {
            ComptimeVarSlot *saved = ct->vars;
            if (stmt->data.for_stmt.is_range) {
                int32_t_c89 start_i = 0;
                int32_t_c89 end_i = 0;
                int32_t_c89 cur;
                if (!ct_eval_expr(ct, stmt->data.for_stmt.iterable, &start_i)) return BOOL_FALSE;
                if (!ct_eval_expr(ct, stmt->data.for_stmt.range_end, &end_i)) return BOOL_FALSE;
                for (cur = start_i; cur < end_i; cur += 1) {
                    ct->vars = saved;
                    ct_bind_var(ct, stmt->data.for_stmt.elem_capture, ct_make_int(ct, cur));
                    if (stmt->data.for_stmt.has_index_capture) {
                        ct_bind_var(ct, stmt->data.for_stmt.index_capture, ct_make_int(ct, cur - start_i));
                    }
                    if (!ct_eval_stmt(ct, stmt->data.for_stmt.body)) { ct->vars = saved; return BOOL_FALSE; }
                    if (ct->has_returned) break;
                    if (ct->has_broken) { ct->has_broken = BOOL_FALSE; break; }
                    ct->has_continued = BOOL_FALSE;
                }
                ct->vars = saved;
                return BOOL_TRUE;
            } else {
                ComptimeVal *iter = ct_eval_lvalue(ct, stmt->data.for_stmt.iterable);
                uint32_t_c89 idx;
                if (iter == NULL) {
                    iter = ct_eval_val(ct, stmt->data.for_stmt.iterable);
                }
                if (iter != NULL && iter->kind == CT_VAL_PTR && iter->pointee != NULL) {
                    iter = iter->pointee;
                }
                if (iter == NULL || (iter->kind != CT_VAL_ARRAY && iter->kind != CT_VAL_SLICE)) {
                    return BOOL_FALSE;
                }
                for (idx = 0U; idx < iter->length; idx += 1U) {
                    ct->vars = saved;
                    if (stmt->data.for_stmt.elem_is_ptr) {
                        ct_bind_var(ct, stmt->data.for_stmt.elem_capture, ct_make_ptr(ct, iter->elements[idx]));
                    } else {
                        ct_bind_cell_ref(ct, stmt->data.for_stmt.elem_capture, iter->elements[idx]);
                    }
                    if (stmt->data.for_stmt.has_index_capture) {
                        ct_bind_var(ct, stmt->data.for_stmt.index_capture, ct_make_int(ct, (int32_t_c89)idx));
                    }
                    if (!ct_eval_stmt(ct, stmt->data.for_stmt.body)) { ct->vars = saved; return BOOL_FALSE; }
                    if (ct->has_returned) break;
                    if (ct->has_broken) { ct->has_broken = BOOL_FALSE; break; }
                    ct->has_continued = BOOL_FALSE;
                }
                ct->vars = saved;
                return BOOL_TRUE;
            }
        }
        case STMT_RETURN: {
            ComptimeVal *v = ct_make_int(ct, 0);
            if (stmt->data.return_stmt.value != NULL) {
                v = ct_eval_val(ct, stmt->data.return_stmt.value);
                if (v == NULL) return BOOL_FALSE;
            }
            ct->return_value = ct_clone_val(ct, v);
            ct->has_returned = BOOL_TRUE;
            return BOOL_TRUE;
        }
        case STMT_BREAK:
            ct->has_broken = BOOL_TRUE;
            return BOOL_TRUE;
        case STMT_CONTINUE:
            ct->has_continued = BOOL_TRUE;
            return BOOL_TRUE;
        case STMT_EXPRESSION: {
            ComptimeVal *dummy = ct_eval_val(ct, stmt->data.expr_stmt.expression);
            return (dummy != NULL) ? BOOL_TRUE : BOOL_FALSE;
        }
        default:
            return BOOL_TRUE;
    }
}

static bool_c89 ct_materialize_expr(MemoryArena *arena,
                                   const ComptimeVal *val,
                                   SourceLocation loc,
                                   Expression *out_expr) {
    uint32_t_c89 i;
    if (val == NULL || out_expr == NULL) return BOOL_FALSE;
    out_expr->location = loc;
    if (val->kind == CT_VAL_INT) {
        out_expr->kind = EXPR_INTEGER_LITERAL;
        out_expr->data.integer_literal.value_hi = (val->int_val < 0) ? 0xFFFFFFFFU : 0U;
        out_expr->data.integer_literal.value_lo = (uint32_t_c89)val->int_val;
        out_expr->data.integer_literal.is_negative = (val->int_val < 0) ? BOOL_TRUE : BOOL_FALSE;
        return BOOL_TRUE;
    }
    if (val->kind == CT_VAL_ARRAY) {
        ExpressionListItem *head = NULL;
        ExpressionListItem *tail = NULL;
        for (i = 0U; i < val->length; i += 1U) {
            Expression *elem_e = (Expression *)memory_arena_allocate_zeroed(arena, sizeof(Expression));
            ExpressionListItem *item = (ExpressionListItem *)memory_arena_allocate_zeroed(arena, sizeof(ExpressionListItem));
            if (!ct_materialize_expr(arena, val->elements[i], loc, elem_e)) return BOOL_FALSE;
            item->expression = elem_e;
            if (head == NULL) head = item; else tail->next = item;
            tail = item;
        }
        out_expr->kind = EXPR_ARRAY_INITIALIZER;
        out_expr->data.array_init.type_expr = NULL;
        out_expr->data.array_init.first_elem = head;
        out_expr->data.array_init.elem_count = val->length;
        return BOOL_TRUE;
    }
    if (val->kind == CT_VAL_STRUCT) {
        FieldInitializer *head = NULL;
        FieldInitializer *tail = NULL;
        for (i = 0U; i < val->field_count; i += 1U) {
            Expression *field_e = (Expression *)memory_arena_allocate_zeroed(arena, sizeof(Expression));
            FieldInitializer *fi = (FieldInitializer *)memory_arena_allocate_zeroed(arena, sizeof(FieldInitializer));
            if (!ct_materialize_expr(arena, val->fields[i].val, loc, field_e)) return BOOL_FALSE;
            fi->field_name = val->fields[i].name;
            fi->value = field_e;
            fi->location = loc;
            if (head == NULL) head = fi; else tail->next = fi;
            tail = fi;
        }
        out_expr->kind = EXPR_STRUCT_INITIALIZER;
        out_expr->data.struct_init.type_expr = NULL;
        out_expr->data.struct_init.first_field = head;
        out_expr->data.struct_init.field_count = val->field_count;
        return BOOL_TRUE;
    }
    if (val->kind == CT_VAL_SLICE) {
        char *buf = (char *)memory_arena_allocate_zeroed(arena, val->length + 1U);
        for (i = 0U; i < val->length; i += 1U) {
            if (val->elements[i] == NULL || val->elements[i]->kind != CT_VAL_INT) return BOOL_FALSE;
            buf[i] = (char)(val->elements[i]->int_val & 0xFF);
        }
        buf[val->length] = '\0';
        out_expr->kind = EXPR_STRING_LITERAL;
        out_expr->data.string_literal.bytes = buf;
        out_expr->data.string_literal.length = val->length;
        return BOOL_TRUE;
    }
    return BOOL_FALSE;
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
            *out_value = (int32_t_c89)expr->data.integer_literal.value_lo;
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
        case EXPR_FIELD_ACCESS: {
            if (expr->data.field_access.base->kind == EXPR_IDENTIFIER) {
                SymbolEntry *sym = lookup_symbol(analyzer, expr->data.field_access.base->data.identifier.name);
                if (sym != NULL && sym->kind == SYMBOL_MODULE && sym->type->kind == SEM_TYPE_MODULE) {
                    SymbolEntry *msym = lookup_symbol_in_scope(sym->type->data.module_type.module_scope,
                                                               expr->data.field_access.field_name);
                    if (msym != NULL && msym->is_public && msym->has_const_int_value) {
                        *out_value = msym->const_int_value;
                        return BOOL_TRUE;
                    }
                }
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
        case EXPR_ENUM_LITERAL:
            *out_value = expr->data.enum_literal.resolved_value;
            return BOOL_TRUE;
        case EXPR_BUILTIN_CALL: {
            if (expr->data.builtin_call.has_const_int_result) {
                *out_value = expr->data.builtin_call.const_int_result;
                return BOOL_TRUE;
            }
            if (string_slice_equals_cstr(expr->data.builtin_call.builtin_name, "@sizeOf") &&
                expr->data.builtin_call.type_arg != NULL) {
                SemanticType *t = resolve_type_expression(analyzer, expr->data.builtin_call.type_arg);
                *out_value = (int32_t_c89)t->size_bytes;
                return BOOL_TRUE;
            }
            if (string_slice_equals_cstr(expr->data.builtin_call.builtin_name, "@alignOf") &&
                expr->data.builtin_call.type_arg != NULL) {
                SemanticType *t = resolve_type_expression(analyzer, expr->data.builtin_call.type_arg);
                *out_value = (int32_t_c89)t->align_bytes;
                return BOOL_TRUE;
            }
            return BOOL_FALSE;
        }
        default:
            return BOOL_FALSE;
    }
}

static bool_c89 evaluate_constant_bool(SemanticAnalyzer *analyzer,
                                       Expression *expr,
                                       bool_c89 *out_value) {
    if (expr == NULL) {
        return BOOL_FALSE;
    }
    if (expr->kind == EXPR_BOOLEAN_LITERAL) {
        *out_value = expr->data.boolean_literal.value;
        return BOOL_TRUE;
    }
    if (expr->kind == EXPR_BUILTIN_CALL && expr->data.builtin_call.has_const_bool_result) {
        *out_value = expr->data.builtin_call.const_bool_result;
        return BOOL_TRUE;
    }
    if (expr->kind == EXPR_UNARY && expr->data.unary.op == UNARY_LOGICAL_NOT) {
        bool_c89 inner;
        if (evaluate_constant_bool(analyzer, expr->data.unary.operand, &inner)) {
            *out_value = inner ? BOOL_FALSE : BOOL_TRUE;
            return BOOL_TRUE;
        }
        return BOOL_FALSE;
    }
    if (expr->kind == EXPR_BINARY) {
        BinaryOperator op = expr->data.binary.op;
        if (op == BINARY_LOGICAL_AND || op == BINARY_LOGICAL_OR) {
            bool_c89 lb, rb;
            if (evaluate_constant_bool(analyzer, expr->data.binary.left, &lb) &&
                evaluate_constant_bool(analyzer, expr->data.binary.right, &rb)) {
                *out_value = (op == BINARY_LOGICAL_AND) ? (lb && rb) : (lb || rb);
                return BOOL_TRUE;
            }
            return BOOL_FALSE;
        }
        {
            int32_t_c89 li, ri;
            if (evaluate_constant_int(analyzer, expr->data.binary.left, &li) &&
                evaluate_constant_int(analyzer, expr->data.binary.right, &ri)) {
                switch (op) {
                    case BINARY_EQUAL:         *out_value = (li == ri) ? BOOL_TRUE : BOOL_FALSE; return BOOL_TRUE;
                    case BINARY_NOT_EQUAL:     *out_value = (li != ri) ? BOOL_TRUE : BOOL_FALSE; return BOOL_TRUE;
                    case BINARY_LESS:          *out_value = (li < ri)  ? BOOL_TRUE : BOOL_FALSE; return BOOL_TRUE;
                    case BINARY_LESS_EQUAL:    *out_value = (li <= ri) ? BOOL_TRUE : BOOL_FALSE; return BOOL_TRUE;
                    case BINARY_GREATER:       *out_value = (li > ri)  ? BOOL_TRUE : BOOL_FALSE; return BOOL_TRUE;
                    case BINARY_GREATER_EQUAL: *out_value = (li >= ri) ? BOOL_TRUE : BOOL_FALSE; return BOOL_TRUE;
                    default: break;
                }
            }
        }
    }
    return BOOL_FALSE;
}

/* --------------------------------------------------------------------------
 * Multi-file @import loader
 * -------------------------------------------------------------------------- */

static char *resolve_import_path(MemoryArena *arena,
                                 const char *base_file,
                                 const char *rel_path) {
    const char *last_slash = NULL;
    const char *p;
    size_t dir_len = 0U;
    size_t rel_len = strlen(rel_path);
    char *out;

    if (base_file != NULL) {
        for (p = base_file; *p != '\0'; p += 1) {
            if (*p == '/' || *p == '\\') {
                last_slash = p;
            }
        }
        if (last_slash != NULL) {
            dir_len = (size_t)(last_slash - base_file) + 1U;
        }
    }

    out = (char *)memory_arena_allocate(arena, dir_len + rel_len + 1U);
    if (dir_len > 0U) {
        memcpy(out, base_file, dir_len);
    }
    memcpy(out + dir_len, rel_path, rel_len);
    out[dir_len + rel_len] = '\0';
    return out;
}

static char *read_imported_source(MemoryArena *arena, const char *path, size_t *out_len) {
    FILE *fp;
    long sz;
    char *buf;
    size_t n;

    fp = fopen(path, "rb");
    if (fp == NULL) {
        return NULL;
    }
    fseek(fp, 0L, SEEK_END);
    sz = ftell(fp);
    fseek(fp, 0L, SEEK_SET);
    if (sz < 0L) {
        fclose(fp);
        return NULL;
    }
    buf = (char *)memory_arena_allocate(arena, (size_t)sz + 1U);
    n = fread(buf, 1U, (size_t)sz, fp);
    fclose(fp);
    buf[n] = '\0';
    *out_len = n;
    return buf;
}

static bool_c89 file_exists_readable(const char *path) {
    FILE *fp;
    if (path == NULL || path[0] == '\0') {
        return BOOL_FALSE;
    }
    fp = fopen(path, "rb");
    if (fp != NULL) {
        fclose(fp);
        return BOOL_TRUE;
    }
    return BOOL_FALSE;
}

static char *resolve_std_module_path(SemanticAnalyzer *analyzer) {
    char candidate[512];
    const char *env_dir;
    static const char *const fallback_paths[4] = {
        "lib/std.zig",
        "../lib/std.zig",
        "../../lib/std.zig",
        "/usr/local/lib/zig/std.zig"
    };
    size_t i;

    if (analyzer->std_lib_path != NULL && analyzer->std_lib_path[0] != '\0') {
        size_t plen = strlen(analyzer->std_lib_path);
        if (plen >= 4U && strcmp(analyzer->std_lib_path + plen - 4U, ".zig") == 0) {
            return memory_arena_duplicate_string(analyzer->arena, analyzer->std_lib_path, plen);
        }
        if (plen + 10U < sizeof(candidate)) {
            sprintf(candidate, "%s/std.zig", analyzer->std_lib_path);
            if (file_exists_readable(candidate)) {
                return memory_arena_duplicate_string(analyzer->arena, candidate, strlen(candidate));
            }
        }
    }

    env_dir = getenv("ZIG_LIB_DIR");
    if (env_dir != NULL && env_dir[0] != '\0' && strlen(env_dir) + 10U < sizeof(candidate)) {
        sprintf(candidate, "%s/std.zig", env_dir);
        if (file_exists_readable(candidate)) {
            return memory_arena_duplicate_string(analyzer->arena, candidate, strlen(candidate));
        }
    }

    for (i = 0U; i < 4U; i += 1U) {
        if (file_exists_readable(fallback_paths[i])) {
            return memory_arena_duplicate_string(analyzer->arena,
                                                 fallback_paths[i],
                                                 strlen(fallback_paths[i]));
        }
    }
    return memory_arena_duplicate_string(analyzer->arena, "lib/std.zig", 11U);
}

static SemanticType *load_imported_module(SemanticAnalyzer *analyzer,
                                          const char *rel_path,
                                          SourceLocation loc) {
    char *full_path;
    LoadedModuleEntry *cached;
    char *source;
    size_t source_len;
    Lexer lexer;
    Parser parser;
    TranslationUnit *mod_unit;
    LexicalScope *saved_scope;
    const char *saved_file;
    LexicalScope *mod_scope;
    SemanticType *mod_type;
    Declaration *decl;
    char mod_prefix[32];

    if (strcmp(rel_path, "std") == 0) {
        full_path = resolve_std_module_path(analyzer);
    } else {
        full_path = resolve_import_path(analyzer->arena, analyzer->current_file_path, rel_path);
    }
    for (cached = analyzer->first_module; cached != NULL; cached = cached->next) {
        if (strcmp(cached->path, full_path) == 0) {
            return cached->module_type;
        }
    }

    source = read_imported_source(analyzer->arena, full_path, &source_len);
    if (source == NULL) {
        diagnostic_report_error_with_detail(analyzer->diagnostics, loc,
                                            "failed to open imported module", full_path);
        return analyzer->type_void;
    }

    lexer_initialize(&lexer, full_path, source, source_len, analyzer->diagnostics);
    parser_initialize(&parser, &lexer, analyzer->arena, analyzer->diagnostics);
    mod_unit = parser_parse_translation_unit(&parser, full_path);

    sprintf(mod_prefix, "m%lu__", (unsigned long)analyzer->next_module_id);
    analyzer->next_module_id += 1U;

    mod_scope = (LexicalScope *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(LexicalScope));
    mod_scope->parent = NULL;

    mod_type = (SemanticType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticType));
    mod_type->kind = SEM_TYPE_MODULE;
    mod_type->data.module_type.file_path = full_path;
    mod_type->data.module_type.module_scope = mod_scope;

    cached = (LoadedModuleEntry *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(LoadedModuleEntry));
    cached->path = full_path;
    cached->module_type = mod_type;
    cached->next = analyzer->first_module;
    analyzer->first_module = cached;

    saved_scope = analyzer->current_scope;
    saved_file = analyzer->current_file_path;
    analyzer->current_scope = mod_scope;
    analyzer->current_file_path = full_path;

    /* Pass 1a: nested @import modules, pre-declared structs, and type aliases */
    for (decl = mod_unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_VARIABLE &&
            decl->data.variable.initializer != NULL &&
            decl->data.variable.initializer->kind == EXPR_BUILTIN_CALL &&
            string_slice_equals_cstr(decl->data.variable.initializer->data.builtin_call.builtin_name, "@import")) {
            SemanticType *sub_mtype = analyze_expression(analyzer, decl->data.variable.initializer, NULL);
            decl->resolved_symbol = define_symbol(analyzer, SYMBOL_MODULE, decl->name, sub_mtype,
                                                  BOOL_TRUE, decl->is_public, decl->linkage, decl->location);
        }
    }
    /* Pre-register compile-time integer constants so array lengths in structs can reference them */
    for (decl = mod_unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_VARIABLE && decl->resolved_symbol == NULL &&
            decl->data.variable.is_const && decl->data.variable.initializer != NULL) {
            SemanticType *vtype = NULL;
            int32_t_c89 cval = 0;
            if (decl->data.variable.type_expr != NULL) {
                if (decl->data.variable.type_expr->kind == TYPE_EXPR_NAMED) {
                    vtype = lookup_builtin_type(analyzer, decl->data.variable.type_expr->data.named.name);
                }
            } else {
                vtype = analyzer->type_comptime_int;
            }
            if (vtype != NULL &&
                ((vtype->kind == SEM_TYPE_INTEGER && vtype->data.integer.bit_width <= 32U) ||
                 vtype->kind == SEM_TYPE_COMPTIME_INT) &&
                evaluate_constant_int(analyzer, decl->data.variable.initializer, &cval)) {
                SymbolEntry *sym = define_symbol(analyzer, SYMBOL_GLOBAL_VARIABLE, decl->name, vtype,
                                                 BOOL_TRUE, decl->is_public, decl->linkage, decl->location);
                sym->has_const_int_value = BOOL_TRUE;
                sym->const_int_value = cval;
                decl->resolved_symbol = sym;
            }
        }
    }
    for (decl = mod_unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_TYPE_ALIAS &&
            decl->data.type_alias.aliased_type->kind == TYPE_EXPR_STRUCT) {
            SemanticType *placeholder = (SemanticType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticType));
            placeholder->kind = SEM_TYPE_STRUCT;
            decl->resolved_symbol = define_symbol(analyzer, SYMBOL_TYPE, decl->name, placeholder,
                                                  BOOL_TRUE, decl->is_public, decl->linkage, decl->location);
        }
    }
    for (decl = mod_unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_TYPE_ALIAS) {
            SemanticType *t = resolve_type_expression(analyzer, decl->data.type_alias.aliased_type);
            if (decl->resolved_symbol != NULL && decl->resolved_symbol->type != NULL &&
                decl->data.type_alias.aliased_type->kind == TYPE_EXPR_STRUCT) {
                *(decl->resolved_symbol->type) = *t;
                decl->data.type_alias.aliased_type->resolved_type = decl->resolved_symbol->type;
            } else {
                decl->resolved_symbol = define_symbol(analyzer, SYMBOL_TYPE, decl->name, t,
                                                      BOOL_TRUE, decl->is_public, decl->linkage, decl->location);
            }
        } else if (decl->kind == DECL_VARIABLE &&
                   decl->resolved_symbol == NULL &&
                   decl->data.variable.is_const &&
                   decl->data.variable.type_expr == NULL &&
                   decl->data.variable.initializer != NULL &&
                   decl->data.variable.initializer->kind == EXPR_FIELD_ACCESS) {
            SemanticType *ft = analyze_expression(analyzer, decl->data.variable.initializer, NULL);
            SymbolEntry *msym = decl->data.variable.initializer->data.field_access.resolved_module_symbol;
            if (msym != NULL && msym->kind == SYMBOL_TYPE) {
                decl->resolved_symbol = define_symbol(analyzer, SYMBOL_TYPE, decl->name, ft,
                                                      BOOL_TRUE, decl->is_public, decl->linkage, decl->location);
            }
        }
    }
    /* Pass 1b: struct/union/opaque methods */
    for (decl = mod_unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_TYPE_ALIAS &&
            (decl->data.type_alias.aliased_type->kind == TYPE_EXPR_STRUCT ||
             decl->data.type_alias.aliased_type->kind == TYPE_EXPR_UNION ||
             decl->data.type_alias.aliased_type->kind == TYPE_EXPR_OPAQUE)) {
            StringSlice mname = format_prefixed_name(analyzer->arena, mod_prefix, decl->name);
            register_struct_methods(analyzer, mname, decl->data.type_alias.aliased_type,
                                    decl->resolved_symbol->type);
        }
    }
    /* Pass 1c: functions and variables */
    for (decl = mod_unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_TEST) {
            char tname_buf[32];
            SemanticType *fn_type;
            SymbolEntry *tsym;

            sprintf(tname_buf, "zig_test_%lu", (unsigned long)analyzer->next_test_id);
            analyzer->next_test_id += 1U;
            decl->emitted_name.data = memory_arena_duplicate_string(analyzer->arena, tname_buf, strlen(tname_buf));
            decl->emitted_name.length = strlen(tname_buf);

            fn_type = (SemanticType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticType));
            fn_type->kind = SEM_TYPE_FUNCTION;
            fn_type->size_bytes = 4U;
            fn_type->align_bytes = 4U;
            fn_type->data.function.return_type = make_error_union_type(analyzer->arena,
                                                                       analyzer->type_error_set,
                                                                       analyzer->type_void);
            tsym = (SymbolEntry *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SymbolEntry));
            tsym->kind = SYMBOL_FUNCTION;
            tsym->name = decl->name;
            tsym->emitted_name = decl->emitted_name;
            tsym->type = fn_type;
            decl->resolved_symbol = tsym;
            continue;
        }
        if (decl->kind == DECL_FUNCTION) {
            if (decl->data.function.has_comptime_params) {
                SymbolEntry *gsym = define_symbol(analyzer, SYMBOL_GENERIC_FUNCTION, decl->name,
                                                  analyzer->type_type, BOOL_TRUE, decl->is_public,
                                                  decl->linkage, decl->location);
                gsym->generic_decl = decl;
                decl->resolved_symbol = gsym;
            } else {
                SemanticType *fn_type = NULL;
                ParameterDecl *param;
                SemanticParamType *ptail = NULL;
                fn_type = (SemanticType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticType));
                fn_type->kind = SEM_TYPE_FUNCTION;
                fn_type->size_bytes = 4U;
                fn_type->align_bytes = 4U;
                for (param = decl->data.function.first_param; param != NULL; param = param->next) {
                    SemanticParamType *pn = (SemanticParamType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticParamType));
                    pn->param_type = resolve_type_expression(analyzer, param->type_expr);
                    if (ptail == NULL) fn_type->data.function.first_param = pn;
                    else ptail->next = pn;
                    ptail = pn;
                    fn_type->data.function.param_count += 1U;
                }
                fn_type->data.function.return_type = resolve_type_expression(analyzer, decl->data.function.return_type);
                if (decl->linkage == LINKAGE_INTERNAL) {
                    decl->emitted_name = format_prefixed_name(analyzer->arena, mod_prefix, decl->name);
                }
                decl->resolved_symbol = define_symbol(analyzer, SYMBOL_FUNCTION, decl->name, fn_type,
                                                      BOOL_TRUE, decl->is_public, decl->linkage, decl->location);
                decl->resolved_symbol->emitted_name = decl->emitted_name;
            }
        } else if (decl->kind == DECL_VARIABLE) {
            SemanticType *vtype = NULL;
            SemanticType *itype = NULL;
            SymbolEntry *sym;
            if (decl->resolved_symbol != NULL) {
                continue;
            }
            if (decl->data.variable.type_expr != NULL) {
                vtype = resolve_type_expression(analyzer, decl->data.variable.type_expr);
            }
            if (decl->data.variable.initializer != NULL) {
                itype = analyze_expression(analyzer, decl->data.variable.initializer, vtype);
            }
            if (vtype == NULL) {
                vtype = (itype != NULL && itype->kind != SEM_TYPE_COMPTIME_INT) ? itype : analyzer->type_i32;
            }
            if (decl->linkage == LINKAGE_INTERNAL) {
                decl->emitted_name = format_prefixed_name(analyzer->arena, mod_prefix, decl->name);
            }
            sym = define_symbol(analyzer, SYMBOL_GLOBAL_VARIABLE, decl->name, vtype,
                                decl->data.variable.is_const, decl->is_public, decl->linkage, decl->location);
            sym->emitted_name = decl->emitted_name;
            if (decl->data.variable.is_const && decl->data.variable.initializer != NULL &&
                ((vtype->kind == SEM_TYPE_INTEGER && vtype->data.integer.bit_width <= 32U) ||
                 vtype->kind == SEM_TYPE_COMPTIME_INT ||
                 vtype->kind == SEM_TYPE_BOOL)) {
                int32_t_c89 cval;
                if (evaluate_constant_int(analyzer, decl->data.variable.initializer, &cval)) {
                    sym->has_const_int_value = BOOL_TRUE;
                    sym->const_int_value = cval;
                }
            }
            decl->resolved_symbol = sym;
        }
    }
    /* Pass 2: function bodies & queue for emission */
    for (decl = mod_unit->first_decl; decl != NULL; ) {
        Declaration *next_decl = decl->next;
        if (decl->kind == DECL_FUNCTION && !decl->data.function.has_comptime_params) {
            if (decl->data.function.body != NULL) {
                analyze_function_body(analyzer, decl);
            }
            queue_extra_declaration(analyzer, decl);
        } else if (decl->kind == DECL_VARIABLE && decl->resolved_symbol != NULL &&
                   decl->resolved_symbol->kind != SYMBOL_MODULE &&
                   decl->resolved_symbol->kind != SYMBOL_TYPE &&
                   !decl->resolved_symbol->has_const_int_value) {
            queue_extra_declaration(analyzer, decl);
        } else if (decl->kind == DECL_TYPE_ALIAS && decl->resolved_symbol != NULL &&
                   decl->resolved_symbol->type != NULL &&
                   (decl->resolved_symbol->type->kind == SEM_TYPE_STRUCT ||
                    decl->resolved_symbol->type->kind == SEM_TYPE_UNION ||
                    decl->resolved_symbol->type->kind == SEM_TYPE_OPAQUE)) {
            SemanticMethodEntry *me = (decl->resolved_symbol->type->kind == SEM_TYPE_STRUCT)
                ? decl->resolved_symbol->type->data.struct_type.first_method
                : (decl->resolved_symbol->type->kind == SEM_TYPE_OPAQUE)
                    ? decl->resolved_symbol->type->data.opaque_type.first_method
                    : NULL;
            for (; me != NULL; me = me->next) {
                if (me->function_decl != NULL && !me->function_decl->data.function.body_analyzed &&
                    me->function_decl->data.function.body != NULL) {
                    analyze_function_body(analyzer, me->function_decl);
                }
            }
        }
        decl = next_decl;
    }

    analyzer->current_scope = saved_scope;
    analyzer->current_file_path = saved_file;
    return mod_type;
}

/* --------------------------------------------------------------------------
 * Type resolution
 * -------------------------------------------------------------------------- */

static SemanticType *lookup_builtin_type(SemanticAnalyzer *analyzer, StringSlice name) {
    if (string_slice_equals_cstr(name, "void")) return analyzer->type_void;
    if (string_slice_equals_cstr(name, "noreturn")) return analyzer->type_void;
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
    if (string_slice_equals_cstr(name, "i64")) return analyzer->type_i64;
    if (string_slice_equals_cstr(name, "u64")) return analyzer->type_u64;
    if (string_slice_equals_cstr(name, "f16")) return analyzer->type_f16;
    if (string_slice_equals_cstr(name, "f32")) return analyzer->type_f32;
    if (string_slice_equals_cstr(name, "f64")) return analyzer->type_f64;
    if (string_slice_equals_cstr(name, "f80")) return analyzer->type_f80;
    if (string_slice_equals_cstr(name, "f128")) return analyzer->type_f128;
    if (string_slice_equals_cstr(name, "comptime_int")) return analyzer->type_comptime_int;
    if (string_slice_equals_cstr(name, "comptime_float")) return analyzer->type_comptime_float;
    if (string_slice_equals_cstr(name, "type")) return analyzer->type_type;
    if (string_slice_equals_cstr(name, "anyerror")) return analyzer->type_error_set;

    /* Arbitrary bit-width integers: u1..u128, i1..i128 */
    if (name.length >= 2U && (name.data[0] == 'u' || name.data[0] == 'i')) {
        uint32_t_c89 bits = 0U;
        size_t idx;
        bool_c89 all_digits = BOOL_TRUE;
        for (idx = 1U; idx < name.length; idx += 1U) {
            if (name.data[idx] < '0' || name.data[idx] > '9') {
                all_digits = BOOL_FALSE;
                break;
            }
            bits = bits * 10U + (uint32_t_c89)(name.data[idx] - '0');
        }
        if (all_digits && bits >= 1U && bits <= 128U) {
            return make_integer_type(analyzer->arena, bits,
                                     (name.data[0] == 'i') ? BOOL_TRUE : BOOL_FALSE);
        }
    }
    return NULL;
}

static SemanticType *build_function_signature_type(SemanticAnalyzer *analyzer,
                                                   Declaration *decl) {
    SemanticType *fn_type;
    ParameterDecl *param;
    SemanticParamType *ptail = NULL;

    fn_type = (SemanticType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticType));
    fn_type->kind = SEM_TYPE_FUNCTION;
    fn_type->size_bytes = 4U;
    fn_type->align_bytes = 4U;

    push_scope(analyzer);
    for (param = decl->data.function.first_param; param != NULL; param = param->next) {
        SemanticParamType *pnode;
        SemanticType *ptype = resolve_type_expression(analyzer, param->type_expr);

        (void)define_symbol(analyzer, SYMBOL_PARAMETER, param->name, ptype,
                            BOOL_TRUE, BOOL_FALSE, LINKAGE_INTERNAL, param->location);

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
    pop_scope(analyzer);
    return fn_type;
}

static SemanticType *lookup_builtin_type(SemanticAnalyzer *analyzer, StringSlice name);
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
                if (sym != NULL && (sym->kind == SYMBOL_TYPE || sym->kind == SYMBOL_MODULE)) {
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
        case TYPE_EXPR_QUALIFIED: {
            SemanticType *mod_type = NULL;
            if (type_expr->data.qualified.base_module != NULL) {
                mod_type = resolve_type_expression(analyzer, type_expr->data.qualified.base_module);
            } else {
                SymbolEntry *msym = lookup_symbol(analyzer, type_expr->data.qualified.module_name);
                if (msym != NULL && msym->kind == SYMBOL_MODULE) {
                    mod_type = msym->type;
                }
            }
            if (mod_type != NULL && mod_type->kind == SEM_TYPE_MODULE) {
                SymbolEntry *tsym = lookup_symbol_in_scope(mod_type->data.module_type.module_scope,
                                                           type_expr->data.qualified.type_name);
                if (tsym != NULL && tsym->is_public &&
                    (tsym->kind == SYMBOL_TYPE || tsym->kind == SYMBOL_MODULE)) {
                    result = tsym->type;
                } else {
                    diagnostic_report_error_with_slice(analyzer->diagnostics,
                                                       type_expr->location,
                                                       "unknown or private type in module",
                                                       type_expr->data.qualified.type_name);
                    result = analyzer->type_i32;
                }
            } else {
                diagnostic_report_error_with_slice(analyzer->diagnostics,
                                                   type_expr->location,
                                                   "unknown module name",
                                                   type_expr->data.qualified.module_name);
                result = analyzer->type_i32;
            }
            break;
        }
        case TYPE_EXPR_CALL: {
            SymbolEntry *gsym = NULL;
            if (type_expr->data.type_call.callee_module != NULL) {
                SemanticType *mtype = resolve_type_expression(analyzer, type_expr->data.type_call.callee_module);
                if (mtype != NULL && mtype->kind == SEM_TYPE_MODULE) {
                    gsym = lookup_symbol_in_scope(mtype->data.module_type.module_scope,
                                                  type_expr->data.type_call.callee_name);
                }
            } else {
                gsym = lookup_symbol(analyzer, type_expr->data.type_call.callee_name);
            }
            if (gsym != NULL && gsym->kind == SYMBOL_GENERIC_FUNCTION) {
                result = instantiate_generic_type(analyzer, gsym,
                                                  type_expr->data.type_call.first_arg,
                                                  type_expr->location);
            } else {
                diagnostic_report_error_with_slice(analyzer->diagnostics,
                                                   type_expr->location,
                                                   "unknown generic type constructor",
                                                   type_expr->data.type_call.callee_name);
                result = analyzer->type_i32;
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
            result->data.pointer.is_volatile = type_expr->data.pointer.is_volatile;
            if (type_expr->data.pointer.align_expr != NULL) {
                int32_t_c89 aval = 0;
                if (evaluate_constant_int(analyzer, type_expr->data.pointer.align_expr, &aval) && aval > 0) {
                    result->data.pointer.pointee_align = (uint32_t_c89)aval;
                }
            }
            break;
        }
        case TYPE_EXPR_SLICE: {
            SemanticType *elem = resolve_type_expression(analyzer, type_expr->data.slice.element_type);
            result = make_slice_type(analyzer->arena, type_expr->data.slice.is_const, elem);
            result->data.slice.has_zero_sentinel = type_expr->data.slice.has_zero_sentinel;
            break;
        }
        case TYPE_EXPR_ARRAY:
        case TYPE_EXPR_VECTOR: {
            SemanticType *elem = resolve_type_expression(analyzer, type_expr->data.array.element_type);
            int32_t_c89 len = 0;
            uint32_t_c89 elem_count;

            if (!evaluate_constant_int(analyzer, type_expr->data.array.length_expr, &len) || len < 0) {
                diagnostic_report_error(analyzer->diagnostics, type_expr->location,
                                        "array/vector length must be a non-negative compile-time integer");
                len = 1;
            }
            elem_count = (uint32_t_c89)len;
            result = (SemanticType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticType));
            result->kind = (type_expr->kind == TYPE_EXPR_VECTOR) ? SEM_TYPE_VECTOR : SEM_TYPE_ARRAY;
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
            result->data.struct_type.is_tuple = type_expr->data.struct_type.is_tuple;
            type_expr->resolved_type = result;

            for (decl_field = type_expr->data.struct_type.first_field;
                 decl_field != NULL;
                 decl_field = decl_field->next) {
                SemanticType *ftype = resolve_type_expression(analyzer, decl_field->type_expr);
                SemanticStructField *sfield;

                if (type_expr->data.struct_type.is_packed && ftype->kind == SEM_TYPE_POINTER) {
                    diagnostic_report_error(analyzer->diagnostics, decl_field->location,
                                            "pointers are forbidden inside packed structs in Zig 0.17");
                }

                {
                    uint32_t_c89 falign = ftype->align_bytes;
                    if (decl_field->align_expr != NULL) {
                        int32_t_c89 aval = 0;
                        if (evaluate_constant_int(analyzer, decl_field->align_expr, &aval) && aval > 0) {
                            if ((uint32_t_c89)aval > falign) {
                                falign = (uint32_t_c89)aval;
                            }
                        }
                    }
                    offset = align_up_u32(offset, falign);
                    if (falign > max_align) {
                        max_align = falign;
                    }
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
        case TYPE_EXPR_UNION: {
            StructFieldDecl *decl_field;
            SemanticStructField *tail = NULL;
            uint32_t_c89 max_payload = 0U;
            uint32_t_c89 max_align = type_expr->data.union_type.is_tagged_enum ? 4U : 1U;
            uint32_t_c89 payload_off = type_expr->data.union_type.is_tagged_enum ? 4U : 0U;
            int32_t_c89 tag_index = 0;

            result = (SemanticType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticType));
            result->kind = SEM_TYPE_UNION;
            result->data.union_type.is_extern = type_expr->data.union_type.is_extern;
            result->data.union_type.is_tagged = type_expr->data.union_type.is_tagged_enum;
            result->data.union_type.payload_offset = payload_off;
            if (type_expr->data.union_type.tag_enum_type != NULL) {
                result->data.union_type.tag_enum_type =
                    resolve_type_expression(analyzer, type_expr->data.union_type.tag_enum_type);
            }

            for (decl_field = type_expr->data.union_type.first_field;
                 decl_field != NULL;
                 decl_field = decl_field->next) {
                SemanticType *ftype = resolve_type_expression(analyzer, decl_field->type_expr);
                SemanticStructField *ufield;

                if (ftype->align_bytes > max_align) {
                    max_align = ftype->align_bytes;
                }
                if (ftype->size_bytes > max_payload) {
                    max_payload = ftype->size_bytes;
                }

                ufield = (SemanticStructField *)memory_arena_allocate_zeroed(analyzer->arena,
                                                                             sizeof(SemanticStructField));
                ufield->name = decl_field->name;
                ufield->field_type = ftype;
                ufield->byte_offset = payload_off;
                ufield->tag_value = tag_index;
                tag_index += 1;

                if (tail == NULL) {
                    result->data.union_type.first_field = ufield;
                } else {
                    tail->next = ufield;
                }
                tail = ufield;
                result->data.union_type.field_count += 1U;
            }

            result->align_bytes = max_align;
            result->size_bytes = align_up_u32(payload_off + max_payload, max_align);
            if (result->size_bytes < 4U) {
                result->size_bytes = 4U;
            }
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
        case TYPE_EXPR_OPAQUE: {
            result = (SemanticType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticType));
            result->kind = SEM_TYPE_OPAQUE;
            result->size_bytes = 0U;
            result->align_bytes = 1U;
            break;
        }
        case TYPE_EXPR_OPTIONAL: {
            SemanticType *child = resolve_type_expression(analyzer, type_expr->data.optional_type.child_type);
            result = make_optional_type(analyzer->arena, child);
            break;
        }
        case TYPE_EXPR_ERROR_SET: {
            EnumVariantDecl *err_item;
            for (err_item = type_expr->data.error_set.first_error; err_item != NULL; err_item = err_item->next) {
                (void)intern_error_code(analyzer, err_item->name);
            }
            result = analyzer->type_error_set;
            break;
        }
        case TYPE_EXPR_ERROR_UNION: {
            SemanticType *eset = NULL;
            SemanticType *payload;
            if (type_expr->data.error_union.error_set_type != NULL) {
                eset = resolve_type_expression(analyzer, type_expr->data.error_union.error_set_type);
            } else {
                eset = analyzer->type_error_set;
            }
            payload = resolve_type_expression(analyzer, type_expr->data.error_union.payload_type);
            result = make_error_union_type(analyzer->arena, eset, payload);
            break;
        }
        case TYPE_EXPR_THIS:
            if (analyzer->current_container_type != NULL) {
                result = analyzer->current_container_type;
            } else {
                diagnostic_report_error(analyzer->diagnostics, type_expr->location,
                                        "'@This()' used outside of a container type");
                result = analyzer->type_i32;
            }
            break;
        case TYPE_EXPR_TYPEOF:
            result = analyze_expression(analyzer, type_expr->data.typeof_type.target_expr, NULL);
            break;
        case TYPE_EXPR_ANYTYPE:
            result = analyzer->type_type;
            break;
        case TYPE_EXPR_SYNTH_TYPE: {
            /* Synthesize type from @Type(.{ .int = .{ .signedness = .signed, .bits = N } }) etc. */
            Expression *te = type_expr->data.typeof_type.target_expr;
            result = analyzer->type_i32;
            if (te != NULL && te->kind == EXPR_STRUCT_INITIALIZER && te->data.struct_init.first_field != NULL) {
                FieldInitializer *f = te->data.struct_init.first_field;
                if (string_slice_equals_cstr(f->field_name, "void")) {
                    result = analyzer->type_void;
                } else if (string_slice_equals_cstr(f->field_name, "bool")) {
                    result = analyzer->type_bool;
                } else if (string_slice_equals_cstr(f->field_name, "int") &&
                           f->value != NULL && f->value->kind == EXPR_STRUCT_INITIALIZER) {
                    FieldInitializer *sub;
                    bool_c89 is_signed = BOOL_TRUE;
                    uint32_t_c89 bits = 32U;
                    for (sub = f->value->data.struct_init.first_field; sub != NULL; sub = sub->next) {
                        if (string_slice_equals_cstr(sub->field_name, "signedness") &&
                            sub->value->kind == EXPR_ENUM_LITERAL) {
                            is_signed = string_slice_equals_cstr(sub->value->data.enum_literal.name, "signed");
                        } else if (string_slice_equals_cstr(sub->field_name, "bits")) {
                            int32_t_c89 bv = 32;
                            if (evaluate_constant_int(analyzer, sub->value, &bv) && bv >= 1 && bv <= 64) {
                                bits = (uint32_t_c89)bv;
                            }
                        }
                    }
                    result = make_integer_type(analyzer->arena, bits, is_signed);
                } else if (string_slice_equals_cstr(f->field_name, "float") &&
                           f->value != NULL && f->value->kind == EXPR_STRUCT_INITIALIZER) {
                    FieldInitializer *sub;
                    uint32_t_c89 bits = 64U;
                    for (sub = f->value->data.struct_init.first_field; sub != NULL; sub = sub->next) {
                        if (string_slice_equals_cstr(sub->field_name, "bits")) {
                            int32_t_c89 bv = 64;
                            if (evaluate_constant_int(analyzer, sub->value, &bv)) {
                                bits = (uint32_t_c89)bv;
                            }
                        }
                    }
                    result = (bits == 32U) ? analyzer->type_f32 : analyzer->type_f64;
                }
            }
            break;
        }
        case TYPE_EXPR_FUNCTION: {
            TypeListItem *item;
            SemanticParamType *ptail = NULL;

            result = (SemanticType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticType));
            result->kind = SEM_TYPE_FUNCTION;
            result->size_bytes = 4U;
            result->align_bytes = 4U;

            for (item = type_expr->data.function_type.first_param_type; item != NULL; item = item->next) {
                SemanticParamType *pnode;
                pnode = (SemanticParamType *)memory_arena_allocate_zeroed(analyzer->arena,
                                                                          sizeof(SemanticParamType));
                pnode->param_type = resolve_type_expression(analyzer, item->type_expr);
                if (ptail == NULL) {
                    result->data.function.first_param = pnode;
                } else {
                    ptail->next = pnode;
                }
                ptail = pnode;
                result->data.function.param_count += 1U;
            }
            result->data.function.return_type =
                resolve_type_expression(analyzer, type_expr->data.function_type.return_type);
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

    if (struct_type == NULL) {
        return NULL;
    }
    if (struct_type->kind == SEM_TYPE_STRUCT) {
        for (field = struct_type->data.struct_type.first_field; field != NULL; field = field->next) {
            if (string_slice_equals(field->name, name)) {
                return field;
            }
        }
    } else if (struct_type->kind == SEM_TYPE_UNION) {
        for (field = struct_type->data.union_type.first_field; field != NULL; field = field->next) {
            if (string_slice_equals(field->name, name)) {
                return field;
            }
        }
    }
    return NULL;
}

static SemanticMethodEntry *find_struct_method(SemanticType *struct_type, StringSlice name) {
    SemanticMethodEntry *method;

    if (struct_type == NULL) {
        return NULL;
    }
    if (struct_type->kind == SEM_TYPE_STRUCT) {
        for (method = struct_type->data.struct_type.first_method; method != NULL; method = method->next) {
            if (string_slice_equals(method->name, name)) {
                return method;
            }
        }
    } else if (struct_type->kind == SEM_TYPE_OPAQUE) {
        for (method = struct_type->data.opaque_type.first_method; method != NULL; method = method->next) {
            if (string_slice_equals(method->name, name)) {
                return method;
            }
        }
    }
    return NULL;
}

static int32_t_c89 typeinfo_tag_id(const SemanticType *type) {
    if (type == NULL) return 0;
    switch (type->kind) {
        case SEM_TYPE_VOID:         return 1;
        case SEM_TYPE_BOOL:         return 2;
        case SEM_TYPE_INTEGER:
        case SEM_TYPE_COMPTIME_INT: return 3;
        case SEM_TYPE_FLOAT:
        case SEM_TYPE_COMPTIME_FLOAT: return 4;
        case SEM_TYPE_POINTER:
        case SEM_TYPE_SLICE:        return 5;
        case SEM_TYPE_ARRAY:        return 6;
        case SEM_TYPE_STRUCT:       return 7;
        case SEM_TYPE_UNION:        return 8;
        case SEM_TYPE_ENUM:         return 9;
        case SEM_TYPE_OPTIONAL:     return 10;
        case SEM_TYPE_ERROR_UNION:  return 11;
        case SEM_TYPE_OPAQUE:       return 12;
        case SEM_TYPE_FUNCTION:     return 13;
        default:                    return 0;
    }
}

static int32_t_c89 lookup_typeinfo_tag_name(StringSlice name) {
    if (string_slice_equals_cstr(name, "void")) return 1;
    if (string_slice_equals_cstr(name, "bool")) return 2;
    if (string_slice_equals_cstr(name, "int")) return 3;
    if (string_slice_equals_cstr(name, "float")) return 4;
    if (string_slice_equals_cstr(name, "pointer")) return 5;
    if (string_slice_equals_cstr(name, "array")) return 6;
    if (string_slice_equals_cstr(name, "struct")) return 7;
    if (string_slice_equals_cstr(name, "union")) return 8;
    if (string_slice_equals_cstr(name, "enum")) return 9;
    if (string_slice_equals_cstr(name, "optional")) return 10;
    if (string_slice_equals_cstr(name, "error_union")) return 11;
    if (string_slice_equals_cstr(name, "opaque")) return 12;
    if (string_slice_equals_cstr(name, "fn")) return 13;
    return -1;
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
 * Comptime generic instantiation
 * -------------------------------------------------------------------------- */

static SemanticType *evaluate_type_arg_expr(SemanticAnalyzer *analyzer, Expression *arg_expr) {
    if (arg_expr->kind == EXPR_IDENTIFIER) {
        SemanticType *bt = lookup_builtin_type(analyzer, arg_expr->data.identifier.name);
        if (bt != NULL) {
            return bt;
        }
        {
            SymbolEntry *sym = lookup_symbol(analyzer, arg_expr->data.identifier.name);
            if (sym != NULL && sym->kind == SYMBOL_TYPE) {
                return sym->type;
            }
        }
    } else if (arg_expr->kind == EXPR_TYPE_LITERAL) {
        return resolve_type_expression(analyzer, arg_expr->data.type_literal.type_expr);
    }
    diagnostic_report_error(analyzer->diagnostics, arg_expr->location,
                            "expected compile-time type argument");
    return analyzer->type_i32;
}

static void append_type_key(char *buf, size_t buf_size, const SemanticType *t) {
    char tmp[32];
    if (t == NULL) {
        strcpy(tmp, "unk");
    } else if (t->kind == SEM_TYPE_INTEGER) {
        sprintf(tmp, "%c%lu", t->data.integer.is_signed ? 'i' : 'u',
                (unsigned long)t->data.integer.bit_width);
    } else if (t->kind == SEM_TYPE_FLOAT) {
        sprintf(tmp, "f%lu", (unsigned long)t->data.float_type.bit_width);
    } else if (t->kind == SEM_TYPE_BOOL) {
        strcpy(tmp, "bool");
    } else if (t->kind == SEM_TYPE_VOID) {
        strcpy(tmp, "void");
    } else if (t->kind == SEM_TYPE_STRUCT && t->data.struct_type.struct_name.length > 0U) {
        size_t n = t->data.struct_type.struct_name.length;
        if (n > 20U) n = 20U;
        memcpy(tmp, t->data.struct_type.struct_name.data, n);
        tmp[n] = '\0';
    } else {
        sprintf(tmp, "t%u", (unsigned int)t->kind);
    }
    if (strlen(buf) + strlen(tmp) + 2U < buf_size) {
        strcat(buf, "_");
        strcat(buf, tmp);
    }
}

static SemanticType *instantiate_generic_type(SemanticAnalyzer *analyzer,
                                              SymbolEntry *gen_sym,
                                              ExpressionListItem *args,
                                              SourceLocation loc) {
    Declaration *tmpl = gen_sym->generic_decl;
    char key_buf[128];
    ParameterDecl *p;
    ExpressionListItem *a;
    GenericInstanceEntry *inst;
    Declaration *cloned;
    LexicalScope *saved_scope;
    SemanticType *saved_ret;
    int32_t_c89 saved_locals;
    uint32_t_c89 saved_loop;
    LabelAnalysisEntry *saved_label;
    SemanticType *saved_container;
    Statement *s;
    SemanticType *result_type = analyzer->type_i32;

    sprintf(key_buf, "%.*s", (int)tmpl->name.length, tmpl->name.data);

    /* Build specialization key */
    for (p = tmpl->data.function.first_param, a = args;
         p != NULL && a != NULL;
         p = p->next, a = a->next) {
        if (p->is_comptime) {
            if (p->type_expr->kind == TYPE_EXPR_NAMED &&
                string_slice_equals_cstr(p->type_expr->data.named.name, "type")) {
                SemanticType *targ = evaluate_type_arg_expr(analyzer, a->expression);
                append_type_key(key_buf, sizeof(key_buf), targ);
            } else {
                int32_t_c89 cval = 0;
                char nbuf[24];
                (void)evaluate_constant_int(analyzer, a->expression, &cval);
                sprintf(nbuf, "_%ld", (long)cval);
                if (strlen(key_buf) + strlen(nbuf) + 1U < sizeof(key_buf)) {
                    strcat(key_buf, nbuf);
                }
            }
        }
    }

    for (inst = analyzer->first_generic_instance; inst != NULL; inst = inst->next) {
        if (inst->template_decl == tmpl && strcmp(inst->mangled_key, key_buf) == 0 &&
            inst->type_result != NULL) {
            return inst->type_result;
        }
    }

    cloned = ast_clone_declaration(analyzer->arena, tmpl);
    saved_scope = analyzer->current_scope;
    saved_ret = analyzer->current_return_type;
    saved_locals = analyzer->current_local_bytes;
    saved_loop = analyzer->loop_depth;
    saved_label = analyzer->current_label;
    saved_container = analyzer->current_container_type;
    if (gen_sym->defining_scope != NULL) {
        analyzer->current_scope = gen_sym->defining_scope;
    }
    push_scope(analyzer);

    for (p = cloned->data.function.first_param, a = args;
         p != NULL && a != NULL;
         p = p->next, a = a->next) {
        if (p->is_comptime) {
            if (p->type_expr->kind == TYPE_EXPR_NAMED &&
                string_slice_equals_cstr(p->type_expr->data.named.name, "type")) {
                LexicalScope *inst_scope = analyzer->current_scope;
                SemanticType *targ;
                analyzer->current_scope = saved_scope;
                targ = evaluate_type_arg_expr(analyzer, a->expression);
                analyzer->current_scope = inst_scope;
                (void)define_symbol(analyzer, SYMBOL_TYPE, p->name, targ,
                                    BOOL_TRUE, BOOL_FALSE, LINKAGE_INTERNAL, p->location);
            } else {
                LexicalScope *inst_scope = analyzer->current_scope;
                int32_t_c89 cval = 0;
                SymbolEntry *csym;
                analyzer->current_scope = saved_scope;
                (void)evaluate_constant_int(analyzer, a->expression, &cval);
                analyzer->current_scope = inst_scope;
                csym = define_symbol(analyzer, SYMBOL_LOCAL_VARIABLE, p->name, analyzer->type_i32,
                                     BOOL_TRUE, BOOL_FALSE, LINKAGE_INTERNAL, p->location);
                csym->has_const_int_value = BOOL_TRUE;
                csym->const_int_value = cval;
            }
        }
    }

    /* Evaluate return statement in type constructor body */
    if (cloned->data.function.body != NULL &&
        cloned->data.function.body->kind == STMT_BLOCK) {
        for (s = cloned->data.function.body->data.block.first_stmt; s != NULL; s = s->next) {
            if (s->kind == STMT_RETURN && s->data.return_stmt.value != NULL &&
                s->data.return_stmt.value->kind == EXPR_TYPE_LITERAL) {
                TypeExpression *te = s->data.return_stmt.value->data.type_literal.type_expr;
                result_type = resolve_type_expression(analyzer, te);
                if (te->kind == TYPE_EXPR_STRUCT) {
                    StringSlice sname;
                    sname.data = memory_arena_duplicate_string(analyzer->arena, key_buf, strlen(key_buf));
                    sname.length = strlen(key_buf);
                    register_struct_methods(analyzer, sname, te, result_type);
                    /* Analyze newly registered generic struct methods while T is in scope! */
                    {
                        SemanticMethodEntry *me;
                        for (me = result_type->data.struct_type.first_method; me != NULL; me = me->next) {
                            analyze_function_body(analyzer, me->function_decl);
                        }
                    }
                }
                break;
            }
        }
    } else {
        diagnostic_report_error(analyzer->diagnostics, loc,
                                "generic type function must return a type literal");
    }

    analyzer->current_scope = saved_scope;
    analyzer->current_return_type = saved_ret;
    analyzer->current_local_bytes = saved_locals;
    analyzer->loop_depth = saved_loop;
    analyzer->current_label = saved_label;
    analyzer->current_container_type = saved_container;

    inst = (GenericInstanceEntry *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(GenericInstanceEntry));
    inst->template_decl = tmpl;
    inst->mangled_key = memory_arena_duplicate_string(analyzer->arena, key_buf, strlen(key_buf));
    inst->type_result = result_type;
    inst->next = analyzer->first_generic_instance;
    analyzer->first_generic_instance = inst;
    return result_type;
}

static SymbolEntry *instantiate_generic_function(SemanticAnalyzer *analyzer,
                                                 SymbolEntry *gen_sym,
                                                 ExpressionListItem *args,
                                                 uint32_t_c89 *out_comptime_mask,
                                                 SourceLocation loc) {
    Declaration *tmpl = gen_sym->generic_decl;
    char key_buf[128];
    ParameterDecl *p;
    ExpressionListItem *a;
    uint32_t_c89 arg_idx = 0U;
    uint32_t_c89 mask = 0U;
    GenericInstanceEntry *inst;
    Declaration *cloned;
    ParameterDecl *runtime_head = NULL;
    ParameterDecl *runtime_tail = NULL;
    uint32_t_c89 runtime_count = 0U;
    LexicalScope *saved_scope;
    SemanticType *saved_ret;
    int32_t_c89 saved_locals;
    uint32_t_c89 saved_loop;
    LabelAnalysisEntry *saved_label;
    SemanticType *fn_type;
    SymbolEntry *fsym;

    (void)loc;
    sprintf(key_buf, "%.*s", (int)tmpl->name.length, tmpl->name.data);

    for (p = tmpl->data.function.first_param, a = args;
         p != NULL && a != NULL;
         p = p->next, a = a->next, arg_idx += 1U) {
        if (p->is_comptime) {
            mask |= (1U << arg_idx);
            if (p->type_expr->kind == TYPE_EXPR_NAMED &&
                string_slice_equals_cstr(p->type_expr->data.named.name, "type")) {
                SemanticType *targ = evaluate_type_arg_expr(analyzer, a->expression);
                append_type_key(key_buf, sizeof(key_buf), targ);
            } else {
                int32_t_c89 cval = 0;
                char nbuf[24];
                (void)evaluate_constant_int(analyzer, a->expression, &cval);
                sprintf(nbuf, "_%ld", (long)cval);
                if (strlen(key_buf) + strlen(nbuf) + 1U < sizeof(key_buf)) {
                    strcat(key_buf, nbuf);
                }
            }
        } else if (p->is_anytype) {
            SemanticType *inferred = analyze_expression(analyzer, a->expression, NULL);
            if (inferred->kind == SEM_TYPE_COMPTIME_INT) {
                inferred = analyzer->type_i32;
            }
            append_type_key(key_buf, sizeof(key_buf), inferred);
        }
    }
    *out_comptime_mask = mask;

    for (inst = analyzer->first_generic_instance; inst != NULL; inst = inst->next) {
        if (inst->template_decl == tmpl && strcmp(inst->mangled_key, key_buf) == 0 &&
            inst->function_symbol != NULL) {
            return inst->function_symbol;
        }
    }

    cloned = ast_clone_declaration(analyzer->arena, tmpl);
    cloned->emitted_name.data = memory_arena_duplicate_string(analyzer->arena, key_buf, strlen(key_buf));
    cloned->emitted_name.length = strlen(key_buf);
    cloned->data.function.has_comptime_params = BOOL_FALSE;

    saved_scope = analyzer->current_scope;
    saved_ret = analyzer->current_return_type;
    saved_locals = analyzer->current_local_bytes;
    saved_loop = analyzer->loop_depth;
    saved_label = analyzer->current_label;

    analyzer->current_scope = (gen_sym->defining_scope != NULL)
                                  ? gen_sym->defining_scope
                                  : analyzer->global_scope;
    push_scope(analyzer);

    /* Bind comptime parameters and strip them from runtime parameter list */
    for (p = cloned->data.function.first_param, a = args;
         p != NULL;
         a = (a != NULL) ? a->next : NULL) {
        ParameterDecl *next_p = p->next;
        p->next = NULL;
        if (p->is_comptime) {
            if (a != NULL && p->type_expr->kind == TYPE_EXPR_NAMED &&
                string_slice_equals_cstr(p->type_expr->data.named.name, "type")) {
                LexicalScope *inst_scope = analyzer->current_scope;
                SemanticType *targ;
                analyzer->current_scope = saved_scope;
                targ = evaluate_type_arg_expr(analyzer, a->expression);
                analyzer->current_scope = inst_scope;
                (void)define_symbol(analyzer, SYMBOL_TYPE, p->name, targ,
                                    BOOL_TRUE, BOOL_FALSE, LINKAGE_INTERNAL, p->location);
            } else if (a != NULL) {
                LexicalScope *inst_scope = analyzer->current_scope;
                int32_t_c89 cval = 0;
                SymbolEntry *csym;
                analyzer->current_scope = saved_scope;
                (void)evaluate_constant_int(analyzer, a->expression, &cval);
                analyzer->current_scope = inst_scope;
                csym = define_symbol(analyzer, SYMBOL_LOCAL_VARIABLE, p->name, analyzer->type_i32,
                                     BOOL_TRUE, BOOL_FALSE, LINKAGE_INTERNAL, p->location);
                csym->has_const_int_value = BOOL_TRUE;
                csym->const_int_value = cval;
            }
        } else {
            if (p->is_anytype && a != NULL) {
                SemanticType *inferred = a->expression->resolved_type;
                if (inferred == NULL || inferred->kind == SEM_TYPE_COMPTIME_INT) {
                    inferred = analyzer->type_i32;
                }
                p->type_expr->resolved_type = inferred;
                p->is_anytype = BOOL_FALSE;
            }
            if (runtime_tail == NULL) {
                runtime_head = p;
            } else {
                runtime_tail->next = p;
            }
            runtime_tail = p;
            runtime_count += 1U;
        }
        p = next_p;
    }
    cloned->data.function.first_param = runtime_head;
    cloned->data.function.param_count = runtime_count;

    fn_type = build_function_signature_type(analyzer, cloned);
    fsym = (SymbolEntry *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SymbolEntry));
    fsym->kind = SYMBOL_FUNCTION;
    fsym->name = cloned->name;
    fsym->emitted_name = cloned->emitted_name;
    fsym->type = fn_type;
    fsym->is_const = BOOL_TRUE;
    cloned->resolved_symbol = fsym;

    analyze_function_body(analyzer, cloned);
    queue_extra_declaration(analyzer, cloned);

    analyzer->current_scope = saved_scope;
    analyzer->current_return_type = saved_ret;
    analyzer->current_local_bytes = saved_locals;
    analyzer->loop_depth = saved_loop;
    analyzer->current_label = saved_label;

    inst = (GenericInstanceEntry *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(GenericInstanceEntry));
    inst->template_decl = tmpl;
    inst->mangled_key = memory_arena_duplicate_string(analyzer->arena, key_buf, strlen(key_buf));
    inst->function_symbol = fsym;
    inst->next = analyzer->first_generic_instance;
    analyzer->first_generic_instance = inst;
    return fsym;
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

    if (string_slice_equals_cstr(name, "@field")) {
        if (arg1 != NULL && arg2 != NULL && arg2->expression->kind == EXPR_STRING_LITERAL) {
            Expression *base_e = arg1->expression;
            StringSlice fname;
            fname.data = arg2->expression->data.string_literal.bytes;
            fname.length = arg2->expression->data.string_literal.length;
            expr->kind = EXPR_FIELD_ACCESS;
            expr->data.field_access.base = base_e;
            expr->data.field_access.field_name = fname;
            expr->data.field_access.resolved_offset = 0;
            expr->data.field_access.resolved_method = NULL;
            expr->data.field_access.resolved_module_symbol = NULL;
            return analyze_expression(analyzer, expr, expected_type);
        }
        diagnostic_report_error(analyzer->diagnostics, expr->location,
                                "@field requires (container, \"field_name\")");
        return analyzer->type_i32;
    }

    if (string_slice_equals_cstr(name, "@typeInfo")) {
        SemanticType *subject = resolve_type_expression(analyzer, expr->data.builtin_call.type_arg);
        SemanticType *ti = (SemanticType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticType));
        ti->kind = SEM_TYPE_TYPEINFO;
        ti->size_bytes = 4U;
        ti->align_bytes = 4U;
        ti->data.typeinfo_type.inspected_type = subject;
        expr->data.builtin_call.typeinfo_subject = subject;
        expr->data.builtin_call.has_const_int_result = BOOL_TRUE;
        expr->data.builtin_call.const_int_result = typeinfo_tag_id(subject);
        return ti;
    }

    if (string_slice_equals_cstr(name, "@compileError")) {
        const char *msg = "compile error";
        if (arg1 != NULL && arg1->expression->kind == EXPR_STRING_LITERAL) {
            msg = arg1->expression->data.string_literal.bytes;
        }
        diagnostic_report_error(analyzer->diagnostics, expr->location, msg);
        return analyzer->type_void;
    }

    if (string_slice_equals_cstr(name, "@hasDecl")) {
        SemanticType *target_type = resolve_type_expression(analyzer, expr->data.builtin_call.type_arg);
        bool_c89 found = BOOL_FALSE;
        if (arg1 != NULL && arg1->expression->kind == EXPR_STRING_LITERAL) {
            StringSlice dname;
            dname.data = arg1->expression->data.string_literal.bytes;
            dname.length = arg1->expression->data.string_literal.length;
            /* Zig 0.17.1: @hasDecl returns true ONLY for public declarations */
            if (target_type->kind == SEM_TYPE_STRUCT) {
                SemanticMethodEntry *me = find_struct_method(target_type, dname);
                if (me != NULL && me->function_symbol->is_public) {
                    found = BOOL_TRUE;
                }
            } else if (target_type->kind == SEM_TYPE_MODULE) {
                SymbolEntry *msym = lookup_symbol_in_scope(target_type->data.module_type.module_scope, dname);
                if (msym != NULL && msym->is_public) {
                    found = BOOL_TRUE;
                }
            }
        }
        expr->data.builtin_call.has_const_bool_result = BOOL_TRUE;
        expr->data.builtin_call.const_bool_result = found;
        return analyzer->type_bool;
    }

    if (string_slice_equals_cstr(name, "@hasField")) {
        SemanticType *target_type = resolve_type_expression(analyzer, expr->data.builtin_call.type_arg);
        bool_c89 found = BOOL_FALSE;
        if (arg1 != NULL && arg1->expression->kind == EXPR_STRING_LITERAL) {
            StringSlice fname;
            fname.data = arg1->expression->data.string_literal.bytes;
            fname.length = arg1->expression->data.string_literal.length;
            if (find_struct_field(target_type, fname) != NULL) {
                found = BOOL_TRUE;
            }
        }
        expr->data.builtin_call.has_const_bool_result = BOOL_TRUE;
        expr->data.builtin_call.const_bool_result = found;
        return analyzer->type_bool;
    }

    if (string_slice_equals_cstr(name, "@splat")) {
        SemanticType *elem_expected = (expected_type != NULL &&
                                       (expected_type->kind == SEM_TYPE_ARRAY ||
                                        expected_type->kind == SEM_TYPE_VECTOR))
                                          ? expected_type->data.array.element_type
                                          : NULL;
        if (arg1 != NULL) {
            (void)analyze_expression(analyzer, arg1->expression, elem_expected);
        }
        return (expected_type != NULL &&
                (expected_type->kind == SEM_TYPE_ARRAY ||
                 expected_type->kind == SEM_TYPE_VECTOR))
                   ? expected_type
                   : analyzer->type_i32;
    }

    if (string_slice_equals_cstr(name, "@bitSizeOf")) {
        SemanticType *t = resolve_type_expression(analyzer, expr->data.builtin_call.type_arg);
        uint32_t_c89 bits = t->size_bytes * 8U;
        if (t->kind == SEM_TYPE_INTEGER) bits = t->data.integer.bit_width;
        else if (t->kind == SEM_TYPE_FLOAT) bits = t->data.float_type.bit_width;
        else if (t->kind == SEM_TYPE_BOOL) bits = 1U;
        expr->data.builtin_call.has_const_int_result = BOOL_TRUE;
        expr->data.builtin_call.const_int_result = (int32_t_c89)bits;
        return (expected_type != NULL && is_integer_or_comptime(expected_type))
                   ? expected_type
                   : analyzer->type_u32;
    }

    if (string_slice_equals_cstr(name, "@offsetOf")) {
        SemanticType *t = resolve_type_expression(analyzer, expr->data.builtin_call.type_arg);
        uint32_t_c89 off = 0U;
        if (arg1 != NULL && arg1->expression->kind == EXPR_STRING_LITERAL) {
            StringSlice fn;
            SemanticStructField *sf;
            fn.data = arg1->expression->data.string_literal.bytes;
            fn.length = arg1->expression->data.string_literal.length;
            sf = find_struct_field(t, fn);
            if (sf != NULL) off = sf->byte_offset;
        }
        expr->data.builtin_call.has_const_int_result = BOOL_TRUE;
        expr->data.builtin_call.const_int_result = (int32_t_c89)off;
        return (expected_type != NULL && is_integer_or_comptime(expected_type))
                   ? expected_type
                   : analyzer->type_u32;
    }

    if (string_slice_equals_cstr(name, "@typeName")) {
        SemanticType *t = resolve_type_expression(analyzer, expr->data.builtin_call.type_arg);
        char name_buf[64];
        size_t nlen;
        if (t->kind == SEM_TYPE_INTEGER) {
            sprintf(name_buf, "%c%lu", t->data.integer.is_signed ? 'i' : 'u',
                    (unsigned long)t->data.integer.bit_width);
        } else if (t->kind == SEM_TYPE_FLOAT) {
            sprintf(name_buf, "f%lu", (unsigned long)t->data.float_type.bit_width);
        } else if (t->kind == SEM_TYPE_BOOL) {
            strcpy(name_buf, "bool");
        } else if (t->kind == SEM_TYPE_VOID) {
            strcpy(name_buf, "void");
        } else if (t->kind == SEM_TYPE_STRUCT && t->data.struct_type.struct_name.length > 0U) {
            size_t cn = t->data.struct_type.struct_name.length;
            if (cn >= sizeof(name_buf)) cn = sizeof(name_buf) - 1U;
            memcpy(name_buf, t->data.struct_type.struct_name.data, cn);
            name_buf[cn] = '\0';
        } else {
            strcpy(name_buf, "type");
        }
        nlen = strlen(name_buf);
        expr->kind = EXPR_STRING_LITERAL;
        expr->data.string_literal.bytes = memory_arena_duplicate_string(analyzer->arena, name_buf, nlen);
        expr->data.string_literal.length = nlen;
        return (expected_type != NULL && expected_type->kind == SEM_TYPE_SLICE)
                   ? expected_type
                   : analyzer->type_c_string;
    }

    if (string_slice_equals_cstr(name, "@clz") ||
        string_slice_equals_cstr(name, "@ctz") ||
        string_slice_equals_cstr(name, "@popCount")) {
        if (arg1 != NULL) {
            (void)analyze_expression(analyzer, arg1->expression, NULL);
        }
        return (expected_type != NULL && is_integer_or_comptime(expected_type))
                   ? expected_type
                   : analyzer->type_u32;
    }

    if (string_slice_equals_cstr(name, "@byteSwap") ||
        string_slice_equals_cstr(name, "@abs")) {
        SemanticType *at = analyzer->type_i32;
        if (arg1 != NULL) {
            at = analyze_expression(analyzer, arg1->expression, expected_type);
        }
        return (at->kind == SEM_TYPE_COMPTIME_INT && expected_type != NULL) ? expected_type : at;
    }

    if (string_slice_equals_cstr(name, "@min") ||
        string_slice_equals_cstr(name, "@max") ||
        string_slice_equals_cstr(name, "@shlExact") ||
        string_slice_equals_cstr(name, "@shrExact")) {
        SemanticType *lt = analyzer->type_i32;
        if (arg1 != NULL) {
            lt = analyze_expression(analyzer, arg1->expression, expected_type);
        }
        if (arg2 != NULL) {
            (void)analyze_expression(analyzer, arg2->expression, lt);
        }
        return (lt->kind == SEM_TYPE_COMPTIME_INT && expected_type != NULL) ? expected_type : lt;
    }

    if (string_slice_equals_cstr(name, "@reduce")) {
        SemanticType *vt = analyzer->type_i32;
        if (arg2 != NULL) {
            vt = analyze_expression(analyzer, arg2->expression, NULL);
            if (vt->kind == SEM_TYPE_VECTOR || vt->kind == SEM_TYPE_ARRAY) {
                return vt->data.array.element_type;
            }
        }
        return vt;
    }

    if (string_slice_equals_cstr(name, "@embedFile")) {
        if (arg1 != NULL && arg1->expression->kind == EXPR_STRING_LITERAL) {
            char *full_path = resolve_import_path(analyzer->arena,
                                                  analyzer->current_file_path,
                                                  arg1->expression->data.string_literal.bytes);
            size_t file_len = 0U;
            char *bytes = read_imported_source(analyzer->arena, full_path, &file_len);
            if (bytes == NULL) {
                diagnostic_report_error_with_detail(analyzer->diagnostics, expr->location,
                                                    "failed to open embedded file", full_path);
                return analyzer->type_c_string;
            }
            expr->kind = EXPR_STRING_LITERAL;
            expr->data.string_literal.bytes = bytes;
            expr->data.string_literal.length = file_len;
            return (expected_type != NULL && expected_type->kind == SEM_TYPE_SLICE)
                       ? expected_type
                       : analyzer->type_c_string;
        }
        diagnostic_report_error(analyzer->diagnostics, expr->location,
                                "@embedFile requires a string literal path");
        return analyzer->type_c_string;
    }

    if (string_slice_equals_cstr(name, "@import")) {
        if (arg1 != NULL && arg1->expression->kind == EXPR_STRING_LITERAL) {
            return load_imported_module(analyzer,
                                        arg1->expression->data.string_literal.bytes,
                                        expr->location);
        }
        diagnostic_report_error(analyzer->diagnostics, expr->location,
                                "@import requires a string literal path");
        return analyzer->type_void;
    }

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

    if (string_slice_equals_cstr(name, "@floatFromInt") ||
        string_slice_equals_cstr(name, "@floatCast")) {
        if (arg1 != NULL) {
            (void)analyze_expression(analyzer, arg1->expression, NULL);
        }
        return (expected_type != NULL && expected_type->kind == SEM_TYPE_FLOAT)
                   ? expected_type
                   : analyzer->type_f64;
    }

    if (string_slice_equals_cstr(name, "@intFromFloat")) {
        if (arg1 != NULL) {
            (void)analyze_expression(analyzer, arg1->expression, NULL);
        }
        return (expected_type != NULL && expected_type->kind == SEM_TYPE_INTEGER)
                   ? expected_type
                   : analyzer->type_i32;
    }

    if (string_slice_equals_cstr(name, "@intCast") ||
        string_slice_equals_cstr(name, "@truncate") ||
        string_slice_equals_cstr(name, "@bitCast") ||
        string_slice_equals_cstr(name, "@ptrCast") ||
        string_slice_equals_cstr(name, "@alignCast") ||
        string_slice_equals_cstr(name, "@ptrFromInt")) {
        SemanticType *arg_t = NULL;
        if (arg1 != NULL) {
            arg_t = analyze_expression(analyzer, arg1->expression, NULL);
        }
        if (expected_type != NULL) {
            return expected_type;
        }
        return (arg_t != NULL) ? arg_t : analyzer->type_i32;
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

static SemanticType *unwrap_expected_payload(SemanticType *expected_type) {
    if (expected_type == NULL) {
        return NULL;
    }
    if (expected_type->kind == SEM_TYPE_OPTIONAL) {
        return expected_type->data.optional_type.child_type;
    }
    if (expected_type->kind == SEM_TYPE_ERROR_UNION) {
        return expected_type->data.error_union.payload_type;
    }
    return expected_type;
}

static SemanticType *analyze_expression(SemanticAnalyzer *analyzer,
                                        Expression *expr,
                                        SemanticType *expected_type) {
    SemanticType *result = analyzer->type_i32;
    SemanticType *inner_expected = unwrap_expected_payload(expected_type);

    if (expr == NULL) {
        return analyzer->type_void;
    }

    switch (expr->kind) {
        case EXPR_INTEGER_LITERAL:
            if (inner_expected != NULL && inner_expected->kind == SEM_TYPE_INTEGER) {
                result = inner_expected;
            } else if (expr->data.integer_literal.value_hi != 0U) {
                result = analyzer->type_i64;
            } else {
                result = analyzer->type_comptime_int;
            }
            break;

        case EXPR_FLOAT_LITERAL:
            if (inner_expected != NULL && inner_expected->kind == SEM_TYPE_FLOAT) {
                result = inner_expected;
            } else {
                result = analyzer->type_f64;
            }
            break;

        case EXPR_CHARACTER_LITERAL:
            if (inner_expected != NULL && inner_expected->kind == SEM_TYPE_INTEGER) {
                result = inner_expected;
            } else {
                result = analyzer->type_u8;
            }
            break;

        case EXPR_STRING_LITERAL:
            if (inner_expected != NULL && inner_expected->kind == SEM_TYPE_SLICE) {
                result = inner_expected;
            } else {
                result = analyzer->type_c_string;
            }
            break;

        case EXPR_BOOLEAN_LITERAL:
            result = analyzer->type_bool;
            break;

        case EXPR_UNDEFINED_LITERAL:
            result = (expected_type != NULL) ? expected_type : analyzer->type_i32;
            break;

        case EXPR_NULL_LITERAL:
            if (expected_type != NULL && expected_type->kind == SEM_TYPE_OPTIONAL) {
                result = expected_type;
            } else {
                result = make_optional_type(analyzer->arena, analyzer->type_i32);
            }
            break;

        case EXPR_UNREACHABLE:
            result = analyzer->type_void;
            break;

        case EXPR_ERROR_VALUE:
            expr->data.error_value.resolved_error_code =
                intern_error_code(analyzer, expr->data.error_value.name);
            result = analyzer->type_error_set;
            break;

        case EXPR_TYPE_LITERAL:
            (void)resolve_type_expression(analyzer, expr->data.type_literal.type_expr);
            result = analyzer->type_type;
            break;

        case EXPR_IDENTIFIER: {
            SymbolEntry *sym = lookup_symbol(analyzer, expr->data.identifier.name);
            if (sym == NULL) {
                SemanticType *bt = lookup_builtin_type(analyzer, expr->data.identifier.name);
                if (bt != NULL) {
                    result = analyzer->type_type;
                } else {
                    diagnostic_report_error_with_slice(analyzer->diagnostics, expr->location,
                                                       "undeclared identifier",
                                                       expr->data.identifier.name);
                    result = analyzer->type_i32;
                }
            } else {
                if (sym->kind == SYMBOL_LOCAL_VARIABLE && !sym->is_const && sym->has_const_int_value) {
                    expr->kind = EXPR_INTEGER_LITERAL;
                    expr->data.integer_literal.value_hi = (sym->const_int_value < 0) ? 0xFFFFFFFFU : 0U;
                    expr->data.integer_literal.value_lo = (uint32_t_c89)sym->const_int_value;
                    result = sym->type;
                    break;
                }
                expr->data.identifier.resolved_symbol = sym;
                result = sym->type;
            }
            break;
        }

        case EXPR_ENUM_LITERAL: {
            if (inner_expected != NULL && inner_expected->kind == SEM_TYPE_ENUM) {
                SemanticEnumVariant *var = find_enum_variant(inner_expected, expr->data.enum_literal.name);
                if (var != NULL) {
                    expr->data.enum_literal.resolved_value = var->value;
                    result = inner_expected;
                } else {
                    diagnostic_report_error_with_slice(analyzer->diagnostics, expr->location,
                                                       "unknown enum variant",
                                                       expr->data.enum_literal.name);
                    result = inner_expected;
                }
            } else if (inner_expected != NULL && inner_expected->kind == SEM_TYPE_UNION &&
                       inner_expected->data.union_type.is_tagged) {
                SemanticStructField *uf = find_struct_field(inner_expected, expr->data.enum_literal.name);
                if (uf != NULL) {
                    expr->data.enum_literal.resolved_value = uf->tag_value;
                    result = analyzer->type_i32;
                } else {
                    diagnostic_report_error_with_slice(analyzer->diagnostics, expr->location,
                                                       "unknown tagged union variant",
                                                       expr->data.enum_literal.name);
                    result = analyzer->type_i32;
                }
            } else if (inner_expected != NULL && inner_expected->kind == SEM_TYPE_TYPEINFO) {
                int32_t_c89 tid = lookup_typeinfo_tag_name(expr->data.enum_literal.name);
                if (tid >= 0) {
                    expr->data.enum_literal.resolved_value = tid;
                    result = inner_expected;
                } else {
                    diagnostic_report_error_with_slice(analyzer->diagnostics, expr->location,
                                                       "unknown @typeInfo tag",
                                                       expr->data.enum_literal.name);
                    result = inner_expected;
                }
            } else {
                diagnostic_report_error_with_slice(analyzer->diagnostics, expr->location,
                                                   "enum literal requires known enum or tagged union type",
                                                   expr->data.enum_literal.name);
                result = analyzer->type_i32;
            }
            break;
        }

        case EXPR_UNARY: {
            if (expr->data.unary.op == UNARY_ADDRESS_OF) {
                SemanticType *operand_type = analyze_expression(analyzer, expr->data.unary.operand, NULL);
                bool_c89 is_const = (operand_type->kind == SEM_TYPE_FUNCTION) ? BOOL_TRUE : BOOL_FALSE;
                result = make_pointer_type(analyzer->arena, POINTER_SINGLE,
                                           is_const, BOOL_FALSE, operand_type);
            } else if (expr->data.unary.op == UNARY_LOGICAL_NOT) {
                (void)analyze_expression(analyzer, expr->data.unary.operand, analyzer->type_bool);
                result = analyzer->type_bool;
            } else {
                result = analyze_expression(analyzer, expr->data.unary.operand, inner_expected);
            }
            break;
        }

        case EXPR_BINARY: {
            BinaryOperator op = expr->data.binary.op;
            if (op == BINARY_CONCAT) {
                (void)analyze_expression(analyzer, expr->data.binary.left, NULL);
                (void)analyze_expression(analyzer, expr->data.binary.right, NULL);
                if (expr->data.binary.left->kind == EXPR_STRING_LITERAL &&
                    expr->data.binary.right->kind == EXPR_STRING_LITERAL) {
                    size_t l1 = expr->data.binary.left->data.string_literal.length;
                    size_t l2 = expr->data.binary.right->data.string_literal.length;
                    char *buf = (char *)memory_arena_allocate(analyzer->arena, l1 + l2 + 1U);
                    memcpy(buf, expr->data.binary.left->data.string_literal.bytes, l1);
                    memcpy(buf + l1, expr->data.binary.right->data.string_literal.bytes, l2);
                    buf[l1 + l2] = '\0';
                    expr->kind = EXPR_STRING_LITERAL;
                    expr->data.string_literal.bytes = buf;
                    expr->data.string_literal.length = l1 + l2;
                    result = (inner_expected != NULL && inner_expected->kind == SEM_TYPE_SLICE)
                                 ? inner_expected
                                 : analyzer->type_c_string;
                    break;
                }
                diagnostic_report_error(analyzer->diagnostics, expr->location,
                                        "'++' currently requires compile-time string literals");
                result = analyzer->type_c_string;
                break;
            }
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
                SemanticType *lt = analyze_expression(analyzer, expr->data.binary.left, inner_expected);
                SemanticType *rt = analyze_expression(analyzer, expr->data.binary.right,
                                                      (lt->kind != SEM_TYPE_COMPTIME_INT) ? lt : inner_expected);
                if (lt->kind == SEM_TYPE_COMPTIME_INT && rt->kind == SEM_TYPE_INTEGER) {
                    expr->data.binary.left->resolved_type = rt;
                    result = rt;
                } else if (lt->kind == SEM_TYPE_COMPTIME_INT && inner_expected != NULL &&
                           inner_expected->kind == SEM_TYPE_INTEGER) {
                    expr->data.binary.left->resolved_type = inner_expected;
                    result = inner_expected;
                } else {
                    result = lt;
                }
            }
            break;
        }

        case EXPR_CALL: {
            SemanticType *callee_type = NULL;
            SemanticType *fn_type = NULL;
            ExpressionListItem *arg = expr->data.call.first_arg;
            SemanticParamType *param = NULL;
            uint32_t_c89 expected_args;

            /* Check for generic function call: max(i32, a, b) */
            if (expr->data.call.callee->kind == EXPR_IDENTIFIER) {
                SymbolEntry *csym = lookup_symbol(analyzer, expr->data.call.callee->data.identifier.name);
                if (csym != NULL && csym->kind == SYMBOL_GENERIC_FUNCTION) {
                    uint32_t_c89 cmask = 0U;
                    SymbolEntry *spec = instantiate_generic_function(analyzer, csym,
                                                                     expr->data.call.first_arg,
                                                                     &cmask, expr->location);
                    uint32_t_c89 aidx = 0U;
                    expr->data.call.resolved_method = spec;
                    expr->data.call.comptime_arg_mask = cmask;
                    fn_type = spec->type;
                    param = fn_type->data.function.first_param;
                    for (arg = expr->data.call.first_arg; arg != NULL; arg = arg->next, aidx += 1U) {
                        if ((cmask & (1U << aidx)) == 0U) {
                            SemanticType *ptype = (param != NULL) ? param->param_type : NULL;
                            (void)analyze_expression(analyzer, arg->expression, ptype);
                            if (param != NULL) param = param->next;
                        }
                    }
                    result = fn_type->data.function.return_type;
                    break;
                }
            }

            /* Check for module function or struct method call: mod.func(...) / obj.method(...) */
            if (expr->data.call.callee->kind == EXPR_FIELD_ACCESS) {
                Expression *fa = expr->data.call.callee;
                SemanticType *base_type = NULL;
                bool_c89 is_type_receiver = BOOL_FALSE;

                if (fa->data.field_access.base->kind == EXPR_IDENTIFIER) {
                    SymbolEntry *bsym = lookup_symbol(analyzer, fa->data.field_access.base->data.identifier.name);
                    if (bsym != NULL && bsym->kind == SYMBOL_MODULE &&
                        bsym->type->kind == SEM_TYPE_MODULE) {
                        SymbolEntry *msym = lookup_symbol_in_scope(bsym->type->data.module_type.module_scope,
                                                                   fa->data.field_access.field_name);
                        if (msym != NULL && msym->is_public && msym->kind == SYMBOL_FUNCTION) {
                            fn_type = msym->type;
                            fa->data.field_access.resolved_method = msym;
                            fa->resolved_type = fn_type;
                            expr->data.call.resolved_method = msym;
                        } else if (msym != NULL && msym->is_public && msym->kind == SYMBOL_GENERIC_FUNCTION) {
                            uint32_t_c89 cmask = 0U;
                            SymbolEntry *spec = instantiate_generic_function(analyzer, msym,
                                                                             expr->data.call.first_arg,
                                                                             &cmask, expr->location);
                            uint32_t_c89 aidx = 0U;
                            expr->data.call.resolved_method = spec;
                            expr->data.call.comptime_arg_mask = cmask;
                            fn_type = spec->type;
                            param = fn_type->data.function.first_param;
                            for (arg = expr->data.call.first_arg; arg != NULL; arg = arg->next, aidx += 1U) {
                                if ((cmask & (1U << aidx)) == 0U) {
                                    SemanticType *ptype = (param != NULL) ? param->param_type : NULL;
                                    (void)analyze_expression(analyzer, arg->expression, ptype);
                                    if (param != NULL) param = param->next;
                                }
                            }
                            result = fn_type->data.function.return_type;
                            break;
                        }
                    } else if (bsym != NULL && bsym->kind == SYMBOL_TYPE &&
                               (bsym->type->kind == SEM_TYPE_STRUCT || bsym->type->kind == SEM_TYPE_OPAQUE)) {
                        base_type = bsym->type;
                        is_type_receiver = BOOL_TRUE;
                        fa->data.field_access.base->data.identifier.resolved_symbol = bsym;
                        fa->data.field_access.base->resolved_type = bsym->type;
                    }
                }
                if (fn_type == NULL && base_type == NULL) {
                    base_type = analyze_expression(analyzer, fa->data.field_access.base, NULL);
                    if (fa->data.field_access.base->kind == EXPR_FIELD_ACCESS &&
                        fa->data.field_access.base->data.field_access.resolved_module_symbol != NULL &&
                        fa->data.field_access.base->data.field_access.resolved_module_symbol->kind == SYMBOL_TYPE) {
                        is_type_receiver = BOOL_TRUE;
                    }
                    if (fa->data.field_access.base->kind == EXPR_CALL &&
                        base_type != NULL &&
                        (base_type->kind == SEM_TYPE_STRUCT || base_type->kind == SEM_TYPE_OPAQUE)) {
                        Expression *inner_call = fa->data.field_access.base;
                        if (inner_call->data.call.resolved_method == NULL) {
                            is_type_receiver = BOOL_TRUE;
                        }
                    }
                }

                if (fn_type == NULL && base_type != NULL && base_type->kind == SEM_TYPE_MODULE) {
                    SymbolEntry *msym = lookup_symbol_in_scope(base_type->data.module_type.module_scope,
                                                               fa->data.field_access.field_name);
                    if (msym != NULL && msym->is_public && msym->kind == SYMBOL_FUNCTION) {
                        fn_type = msym->type;
                        fa->data.field_access.resolved_method = msym;
                        fa->resolved_type = fn_type;
                        expr->data.call.resolved_method = msym;
                    } else if (msym != NULL && msym->is_public && msym->kind == SYMBOL_GENERIC_FUNCTION) {
                        if (msym->generic_decl != NULL &&
                            msym->generic_decl->data.function.return_type != NULL &&
                            msym->generic_decl->data.function.return_type->kind == TYPE_EXPR_NAMED &&
                            string_slice_equals_cstr(msym->generic_decl->data.function.return_type->data.named.name, "type")) {
                            result = instantiate_generic_type(analyzer, msym,
                                                              expr->data.call.first_arg,
                                                              expr->location);
                            break;
                        }
                        {
                            uint32_t_c89 cmask = 0U;
                            SymbolEntry *spec = instantiate_generic_function(analyzer, msym,
                                                                             expr->data.call.first_arg,
                                                                             &cmask, expr->location);
                            uint32_t_c89 aidx = 0U;
                            expr->data.call.resolved_method = spec;
                            expr->data.call.comptime_arg_mask = cmask;
                            fn_type = spec->type;
                            param = fn_type->data.function.first_param;
                            for (arg = expr->data.call.first_arg; arg != NULL; arg = arg->next, aidx += 1U) {
                                if ((cmask & (1U << aidx)) == 0U) {
                                    SemanticType *ptype = (param != NULL) ? param->param_type : NULL;
                                    (void)analyze_expression(analyzer, arg->expression, ptype);
                                    if (param != NULL) param = param->next;
                                }
                            }
                            result = fn_type->data.function.return_type;
                            break;
                        }
                    }
                }

                if (fn_type == NULL) {
                    SemanticType *struct_type = base_type;
                    if (struct_type != NULL && struct_type->kind == SEM_TYPE_POINTER &&
                        (struct_type->data.pointer.element_type->kind == SEM_TYPE_STRUCT ||
                         struct_type->data.pointer.element_type->kind == SEM_TYPE_OPAQUE)) {
                        struct_type = struct_type->data.pointer.element_type;
                    }
                    if (struct_type != NULL &&
                        (struct_type->kind == SEM_TYPE_STRUCT || struct_type->kind == SEM_TYPE_OPAQUE)) {
                        SemanticMethodEntry *mentry = find_struct_method(struct_type, fa->data.field_access.field_name);
                        if (mentry != NULL) {
                            fn_type = mentry->function_symbol->type;
                            fa->data.field_access.resolved_method = mentry->function_symbol;
                            fa->resolved_type = fn_type;
                            expr->data.call.resolved_method = mentry->function_symbol;
                            if (!is_type_receiver) {
                                expr->data.call.is_method_call = BOOL_TRUE;
                                expr->data.call.method_receiver = fa->data.field_access.base;
                                if (fn_type->data.function.first_param != NULL &&
                                    fn_type->data.function.first_param->param_type->kind == SEM_TYPE_POINTER &&
                                    base_type->kind == SEM_TYPE_STRUCT) {
                                    expr->data.call.receiver_needs_address = BOOL_TRUE;
                                }
                            }
                        }
                    }
                }
            }

            if (fn_type == NULL) {
                callee_type = analyze_expression(analyzer, expr->data.call.callee, NULL);
                if (callee_type->kind == SEM_TYPE_FUNCTION) {
                    fn_type = callee_type;
                } else if (callee_type->kind == SEM_TYPE_POINTER &&
                           callee_type->data.pointer.element_type->kind == SEM_TYPE_FUNCTION) {
                    fn_type = callee_type->data.pointer.element_type;
                }
            }

            if (fn_type != NULL && fn_type->kind == SEM_TYPE_FUNCTION) {
                param = fn_type->data.function.first_param;
                expected_args = fn_type->data.function.param_count;
                if (expr->data.call.is_method_call && expected_args > 0U) {
                    expected_args -= 1U;
                    param = (param != NULL) ? param->next : NULL;
                }
                if (expr->data.call.arg_count != expected_args) {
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
                result = fn_type->data.function.return_type;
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
            result = analyze_builtin_call(analyzer, expr, inner_expected);
            break;

        case EXPR_INDEX: {
            SemanticType *base_type = analyze_expression(analyzer, expr->data.index_access.base, NULL);
            (void)analyze_expression(analyzer, expr->data.index_access.index, analyzer->type_u32);
            if (base_type->kind == SEM_TYPE_ARRAY || base_type->kind == SEM_TYPE_VECTOR) {
                result = base_type->data.array.element_type;
            } else if (base_type->kind == SEM_TYPE_POINTER) {
                result = base_type->data.pointer.element_type;
            } else if (base_type->kind == SEM_TYPE_SLICE) {
                result = base_type->data.slice.element_type;
            } else if (base_type->kind == SEM_TYPE_STRUCT && base_type->data.struct_type.is_tuple) {
                int32_t_c89 tidx = 0;
                SemanticStructField *f = base_type->data.struct_type.first_field;
                if (evaluate_constant_int(analyzer, expr->data.index_access.index, &tidx) && tidx >= 0) {
                    int32_t_c89 k = 0;
                    while (f != NULL && k < tidx) {
                        f = f->next;
                        k += 1;
                    }
                    if (f != NULL) {
                        /* Rewrite tuple indexing t[idx] to field access at resolved_offset */
                        Expression *base_e = expr->data.index_access.base;
                        expr->kind = EXPR_FIELD_ACCESS;
                        expr->data.field_access.base = base_e;
                        expr->data.field_access.field_name = f->name;
                        expr->data.field_access.resolved_offset = (int32_t_c89)f->byte_offset;
                        expr->data.field_access.resolved_method = NULL;
                        expr->data.field_access.resolved_module_symbol = NULL;
                        result = f->field_type;
                        break;
                    }
                }
                diagnostic_report_error(analyzer->diagnostics, expr->location,
                                        "tuple index out of bounds or not compile-time constant");
                result = analyzer->type_i32;
            } else {
                diagnostic_report_error(analyzer->diagnostics, expr->location,
                                        "cannot index non-array/non-pointer expression");
                result = analyzer->type_i32;
            }
            break;
        }

        case EXPR_SLICE: {
            SemanticType *base_type = analyze_expression(analyzer, expr->data.slice_expr.base, NULL);
            SemanticType *elem_type = analyzer->type_u8;
            bool_c89 is_const = BOOL_FALSE;

            if (expr->data.slice_expr.start_expr != NULL) {
                (void)analyze_expression(analyzer, expr->data.slice_expr.start_expr, analyzer->type_u32);
            }
            if (expr->data.slice_expr.end_expr != NULL) {
                (void)analyze_expression(analyzer, expr->data.slice_expr.end_expr, analyzer->type_u32);
            }

            if (base_type->kind == SEM_TYPE_ARRAY) {
                elem_type = base_type->data.array.element_type;
            } else if (base_type->kind == SEM_TYPE_SLICE) {
                elem_type = base_type->data.slice.element_type;
                is_const = base_type->data.slice.is_const;
            } else if (base_type->kind == SEM_TYPE_POINTER) {
                elem_type = base_type->data.pointer.element_type;
                is_const = base_type->data.pointer.is_const;
            } else {
                diagnostic_report_error(analyzer->diagnostics, expr->location,
                                        "cannot slice expression of this type");
            }
            result = make_slice_type(analyzer->arena, is_const, elem_type);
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

        case EXPR_UNWRAP_OPTIONAL: {
            SemanticType *op_type = analyze_expression(analyzer, expr->data.unwrap_optional.operand, NULL);
            if (op_type->kind == SEM_TYPE_OPTIONAL) {
                result = op_type->data.optional_type.child_type;
            } else {
                diagnostic_report_error(analyzer->diagnostics, expr->location,
                                        "'.?' requires an optional expression");
                result = op_type;
            }
            break;
        }

        case EXPR_ORELSE: {
            SemanticType *lt = analyze_expression(analyzer, expr->data.orelse_expr.left, NULL);
            SemanticType *payload_t = (lt->kind == SEM_TYPE_OPTIONAL)
                                          ? lt->data.optional_type.child_type
                                          : lt;
            if (expr->data.orelse_expr.fallback_stmt != NULL) {
                analyze_statement(analyzer, expr->data.orelse_expr.fallback_stmt);
            } else if (expr->data.orelse_expr.right != NULL) {
                (void)analyze_expression(analyzer, expr->data.orelse_expr.right, payload_t);
            }
            result = payload_t;
            break;
        }

        case EXPR_TRY: {
            SemanticType *op_type = analyze_expression(analyzer, expr->data.try_expr.operand, NULL);
            if (op_type->kind == SEM_TYPE_ERROR_UNION) {
                result = op_type->data.error_union.payload_type;
            } else {
                diagnostic_report_error(analyzer->diagnostics, expr->location,
                                        "'try' requires an error union expression");
                result = op_type;
            }
            break;
        }

        case EXPR_CATCH: {
            SemanticType *lt = analyze_expression(analyzer, expr->data.catch_expr.left, NULL);
            SemanticType *payload_t = (lt->kind == SEM_TYPE_ERROR_UNION)
                                          ? lt->data.error_union.payload_type
                                          : lt;
            if (expr->data.catch_expr.has_capture) {
                SymbolEntry *esym;
                push_scope(analyzer);
                esym = define_symbol(analyzer, SYMBOL_LOCAL_VARIABLE,
                                     expr->data.catch_expr.capture_name,
                                     analyzer->type_error_set,
                                     BOOL_TRUE, BOOL_FALSE, LINKAGE_INTERNAL,
                                     expr->location);
                esym->stack_offset = allocate_local_storage(analyzer, analyzer->type_error_set);
                expr->data.catch_expr.capture_symbol = esym;
            }
            if (expr->data.catch_expr.fallback_stmt != NULL) {
                analyze_statement(analyzer, expr->data.catch_expr.fallback_stmt);
            } else if (expr->data.catch_expr.fallback_expr != NULL) {
                (void)analyze_expression(analyzer, expr->data.catch_expr.fallback_expr, payload_t);
            }
            if (expr->data.catch_expr.has_capture) {
                pop_scope(analyzer);
            }
            result = payload_t;
            break;
        }

        case EXPR_FIELD_ACCESS: {
            SemanticType *base_type;
            if (expr->data.field_access.base->kind == EXPR_IDENTIFIER) {
                SymbolEntry *sym = lookup_symbol(analyzer, expr->data.field_access.base->data.identifier.name);
                if (sym != NULL && sym->kind == SYMBOL_MODULE &&
                    sym->type->kind == SEM_TYPE_MODULE) {
                    SymbolEntry *msym = lookup_symbol_in_scope(sym->type->data.module_type.module_scope,
                                                               expr->data.field_access.field_name);
                    if (msym != NULL && msym->is_public) {
                        if (msym->kind == SYMBOL_FUNCTION) {
                            expr->data.field_access.resolved_method = msym;
                        } else {
                            expr->data.field_access.resolved_module_symbol = msym;
                        }
                        result = msym->type;
                        break;
                    }
                    diagnostic_report_error_with_slice(analyzer->diagnostics, expr->location,
                                                       "unknown or private symbol in module",
                                                       expr->data.field_access.field_name);
                    result = analyzer->type_i32;
                    break;
                }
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
                if (sym != NULL && sym->kind == SYMBOL_TYPE && sym->type->kind == SEM_TYPE_STRUCT) {
                    SemanticMethodEntry *mentry = find_struct_method(sym->type, expr->data.field_access.field_name);
                    if (mentry != NULL) {
                        expr->data.field_access.resolved_method = mentry->function_symbol;
                        result = mentry->function_symbol->type;
                        break;
                    }
                }
            }

            base_type = analyze_expression(analyzer, expr->data.field_access.base, NULL);
            if (base_type->kind == SEM_TYPE_MODULE) {
                SymbolEntry *msym = lookup_symbol_in_scope(base_type->data.module_type.module_scope,
                                                           expr->data.field_access.field_name);
                if (msym != NULL && msym->is_public) {
                    if (msym->kind == SYMBOL_FUNCTION) {
                        expr->data.field_access.resolved_method = msym;
                    } else {
                        expr->data.field_access.resolved_module_symbol = msym;
                    }
                    result = msym->type;
                    break;
                }
                diagnostic_report_error_with_slice(analyzer->diagnostics, expr->location,
                                                   "unknown or private symbol in module",
                                                   expr->data.field_access.field_name);
                result = analyzer->type_i32;
                break;
            }
            if (base_type->kind == SEM_TYPE_ENUM) {
                SemanticEnumVariant *var = find_enum_variant(base_type, expr->data.field_access.field_name);
                if (var != NULL) {
                    expr->data.field_access.resolved_offset = var->value;
                    result = base_type;
                    break;
                }
                diagnostic_report_error_with_slice(analyzer->diagnostics, expr->location,
                                                   "unknown enum variant",
                                                   expr->data.field_access.field_name);
                result = base_type;
                break;
            }
            if (base_type->kind == SEM_TYPE_POINTER &&
                (base_type->data.pointer.element_type->kind == SEM_TYPE_STRUCT ||
                 base_type->data.pointer.element_type->kind == SEM_TYPE_UNION)) {
                base_type = base_type->data.pointer.element_type;
            }

            if (base_type->kind == SEM_TYPE_TYPEINFO) {
                SemanticType *inspected = base_type->data.typeinfo_type.inspected_type;
                StringSlice fn = expr->data.field_access.field_name;
                if (string_slice_equals_cstr(fn, "int") ||
                    string_slice_equals_cstr(fn, "float") ||
                    string_slice_equals_cstr(fn, "array") ||
                    string_slice_equals_cstr(fn, "struct") ||
                    string_slice_equals_cstr(fn, "enum") ||
                    string_slice_equals_cstr(fn, "fields")) {
                    result = base_type;
                    break;
                }
                if (string_slice_equals_cstr(fn, "bits")) {
                    uint32_t_c89 bits = 0U;
                    if (inspected->kind == SEM_TYPE_INTEGER) bits = inspected->data.integer.bit_width;
                    else if (inspected->kind == SEM_TYPE_FLOAT) bits = inspected->data.float_type.bit_width;
                    expr->kind = EXPR_INTEGER_LITERAL;
                    expr->data.integer_literal.value_hi = 0U;
                    expr->data.integer_literal.value_lo = bits;
                    result = analyzer->type_u32;
                    break;
                }
                if (string_slice_equals_cstr(fn, "len")) {
                    uint32_t_c89 len = 0U;
                    if (inspected->kind == SEM_TYPE_ARRAY) len = inspected->data.array.length;
                    else if (inspected->kind == SEM_TYPE_STRUCT) len = inspected->data.struct_type.field_count;
                    else if (inspected->kind == SEM_TYPE_UNION) len = inspected->data.union_type.field_count;
                    else if (inspected->kind == SEM_TYPE_ENUM) len = inspected->data.enum_type.variant_count;
                    expr->kind = EXPR_INTEGER_LITERAL;
                    expr->data.integer_literal.value_hi = 0U;
                    expr->data.integer_literal.value_lo = len;
                    result = analyzer->type_u32;
                    break;
                }
                if (string_slice_equals_cstr(fn, "signedness")) {
                    uint32_t_c89 s = (inspected->kind == SEM_TYPE_INTEGER &&
                                      inspected->data.integer.is_signed) ? 1U : 0U;
                    expr->kind = EXPR_INTEGER_LITERAL;
                    expr->data.integer_literal.value_hi = 0U;
                    expr->data.integer_literal.value_lo = s;
                    result = analyzer->type_u32;
                    break;
                }
            }

            if (base_type->kind == SEM_TYPE_STRUCT || base_type->kind == SEM_TYPE_UNION) {
                SemanticStructField *field = find_struct_field(base_type, expr->data.field_access.field_name);
                if (field != NULL) {
                    expr->data.field_access.resolved_offset = (int32_t_c89)field->byte_offset;
                    result = field->field_type;
                } else {
                    diagnostic_report_error_with_slice(analyzer->diagnostics, expr->location,
                                                       "unknown struct/union field",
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
            SemanticType *cond_t;
            SemanticType *tt;
            SemanticType *et;
            cond_t = analyze_expression(analyzer, expr->data.if_expr.condition,
                                        expr->data.if_expr.has_capture ? NULL : analyzer->type_bool);
            if (expr->data.if_expr.has_capture) {
                SemanticType *cap_t = cond_t;
                if (cond_t->kind == SEM_TYPE_OPTIONAL) {
                    cap_t = cond_t->data.optional_type.child_type;
                } else if (cond_t->kind == SEM_TYPE_ERROR_UNION) {
                    cap_t = cond_t->data.error_union.payload_type;
                }
                push_scope(analyzer);
                if (!string_slice_equals_cstr(expr->data.if_expr.capture_name, "_")) {
                    SymbolEntry *csym = define_symbol(analyzer, SYMBOL_LOCAL_VARIABLE,
                                                      expr->data.if_expr.capture_name, cap_t,
                                                      BOOL_TRUE, BOOL_FALSE, LINKAGE_INTERNAL, expr->location);
                    csym->stack_offset = allocate_local_storage(analyzer, cap_t);
                    expr->data.if_expr.capture_symbol = csym;
                }
                tt = analyze_expression(analyzer, expr->data.if_expr.then_expr, inner_expected);
                pop_scope(analyzer);
            } else {
                tt = analyze_expression(analyzer, expr->data.if_expr.then_expr, inner_expected);
            }
            if (expr->data.if_expr.has_else_capture) {
                push_scope(analyzer);
                if (!string_slice_equals_cstr(expr->data.if_expr.else_capture_name, "_")) {
                    SymbolEntry *esym = define_symbol(analyzer, SYMBOL_LOCAL_VARIABLE,
                                                      expr->data.if_expr.else_capture_name, analyzer->type_error_set,
                                                      BOOL_TRUE, BOOL_FALSE, LINKAGE_INTERNAL, expr->location);
                    esym->stack_offset = allocate_local_storage(analyzer, analyzer->type_error_set);
                    expr->data.if_expr.else_capture_symbol = esym;
                }
                et = analyze_expression(analyzer, expr->data.if_expr.else_expr,
                                        (tt->kind != SEM_TYPE_COMPTIME_INT) ? tt : inner_expected);
                pop_scope(analyzer);
            } else {
                et = analyze_expression(analyzer, expr->data.if_expr.else_expr,
                                        (tt->kind != SEM_TYPE_COMPTIME_INT) ? tt : inner_expected);
            }
            result = (tt->kind == SEM_TYPE_COMPTIME_INT) ? et : tt;
            break;
        }

        case EXPR_SWITCH: {
            SemanticType *subj_type = analyze_expression(analyzer, expr->data.switch_expr.subject, NULL);
            SwitchProng *prong;
            SemanticType *prong_result = (inner_expected != NULL) ? inner_expected : analyzer->type_void;
            bool_c89 have_expr_result = BOOL_FALSE;

            for (prong = expr->data.switch_expr.first_prong; prong != NULL; prong = prong->next) {
                SwitchCaseItem *citem;
                SemanticType *capture_payload_type = subj_type;

                for (citem = prong->first_case; citem != NULL; citem = citem->next) {
                    (void)analyze_expression(analyzer, citem->low_expr, subj_type);
                    if (citem->high_expr != NULL) {
                        (void)analyze_expression(analyzer, citem->high_expr, subj_type);
                    }
                    if (subj_type->kind == SEM_TYPE_UNION &&
                        citem->low_expr->kind == EXPR_ENUM_LITERAL) {
                        SemanticStructField *uf = find_struct_field(subj_type, citem->low_expr->data.enum_literal.name);
                        if (uf != NULL) {
                            capture_payload_type = uf->field_type;
                        }
                    }
                }

                if (prong->has_capture) {
                    SemanticType *cap_t = prong->capture_is_ptr
                                              ? make_pointer_type(analyzer->arena, POINTER_SINGLE,
                                                                  BOOL_FALSE, BOOL_FALSE, capture_payload_type)
                                              : capture_payload_type;
                    SymbolEntry *csym;
                    push_scope(analyzer);
                    csym = define_symbol(analyzer, SYMBOL_LOCAL_VARIABLE,
                                         prong->capture_name, cap_t,
                                         BOOL_TRUE, BOOL_FALSE, LINKAGE_INTERNAL,
                                         prong->location);
                    csym->stack_offset = allocate_local_storage(analyzer, cap_t);
                    prong->capture_symbol = csym;
                }

                if (prong->result_stmt != NULL) {
                    analyze_statement(analyzer, prong->result_stmt);
                } else if (prong->result_expr != NULL) {
                    SemanticType *pt = analyze_expression(analyzer, prong->result_expr, inner_expected);
                    if (!have_expr_result || prong_result->kind == SEM_TYPE_COMPTIME_INT) {
                        prong_result = pt;
                        have_expr_result = BOOL_TRUE;
                    }
                }

                if (prong->has_capture) {
                    pop_scope(analyzer);
                }
            }
            result = have_expr_result ? prong_result : analyzer->type_void;
            break;
        }

        case EXPR_LABELED_BLOCK: {
            LabelAnalysisEntry lentry;
            lentry.label = expr->data.labeled_block.label;
            lentry.is_block = BOOL_TRUE;
            lentry.result_type = (inner_expected != NULL) ? inner_expected : analyzer->type_void;
            lentry.parent = analyzer->current_label;
            analyzer->current_label = &lentry;

            analyze_statement(analyzer, expr->data.labeled_block.body);

            analyzer->current_label = lentry.parent;
            result = lentry.result_type;
            break;
        }

        case EXPR_COMPTIME: {
            ComptimeEvalState ct;
            ComptimeVal *cval;
            memset(&ct, 0, sizeof(ct));
            ct.analyzer = analyzer;
            cval = ct_eval_val(&ct, expr->data.unary.operand);
            if (cval != NULL && cval->kind == CT_VAL_INT) {
                expr->kind = EXPR_INTEGER_LITERAL;
                expr->data.integer_literal.value_hi = (cval->int_val < 0) ? 0xFFFFFFFFU : 0U;
                expr->data.integer_literal.value_lo = (uint32_t_c89)cval->int_val;
                result = (inner_expected != NULL && inner_expected->kind == SEM_TYPE_INTEGER)
                             ? inner_expected
                             : analyzer->type_comptime_int;
            } else if (cval != NULL && ct_materialize_expr(analyzer->arena, cval, expr->location, expr)) {
                result = analyze_expression(analyzer, expr, inner_expected);
            } else {
                result = analyze_expression(analyzer, expr->data.unary.operand, inner_expected);
            }
            break;
        }

        case EXPR_INLINE_ASM: {
            AsmOperand *op;
            result = analyzer->type_void;
            for (op = expr->data.inline_asm.first_input; op != NULL; op = op->next) {
                (void)analyze_expression(analyzer, op->operand_expr, NULL);
            }
            for (op = expr->data.inline_asm.first_output; op != NULL; op = op->next) {
                if (op->is_return_type) {
                    result = resolve_type_expression(analyzer, op->return_type_expr);
                } else if (op->operand_expr != NULL) {
                    (void)analyze_expression(analyzer, op->operand_expr, NULL);
                }
            }
            break;
        }

        case EXPR_STRUCT_INITIALIZER: {
            SemanticType *stype;
            FieldInitializer *init;

            if (expr->data.struct_init.type_expr != NULL) {
                stype = resolve_type_expression(analyzer, expr->data.struct_init.type_expr);
            } else {
                stype = inner_expected;
            }

            if (stype == NULL || (stype->kind != SEM_TYPE_STRUCT && stype->kind != SEM_TYPE_UNION)) {
                diagnostic_report_error(analyzer->diagnostics, expr->location,
                                        "struct/union initializer requires a struct or union type");
                result = analyzer->type_i32;
            } else {
                for (init = expr->data.struct_init.first_field; init != NULL; init = init->next) {
                    SemanticStructField *field = find_struct_field(stype, init->field_name);
                    if (field == NULL) {
                        diagnostic_report_error_with_slice(analyzer->diagnostics, init->location,
                                                           "unknown field in struct/union initializer",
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
                atype = inner_expected;
            }

            if (atype != NULL && (atype->kind == SEM_TYPE_ARRAY || atype->kind == SEM_TYPE_VECTOR)) {
                for (item = expr->data.array_init.first_elem; item != NULL; item = item->next) {
                    (void)analyze_expression(analyzer, item->expression, atype->data.array.element_type);
                }
                result = atype;
            } else if (atype != NULL && atype->kind == SEM_TYPE_STRUCT && atype->data.struct_type.is_tuple) {
                SemanticStructField *f = atype->data.struct_type.first_field;
                for (item = expr->data.array_init.first_elem; item != NULL; item = item->next) {
                    (void)analyze_expression(analyzer, item->expression, (f != NULL) ? f->field_type : NULL);
                    if (f != NULL) f = f->next;
                }
                result = atype;
            } else {
                /* Anonymous tuple literal .{ a, b, ... } */
                SemanticType *tup;
                SemanticStructField *ftail = NULL;
                uint32_t_c89 offset = 0U;
                uint32_t_c89 max_align = 1U;
                uint32_t_c89 idx = 0U;

                tup = (SemanticType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticType));
                tup->kind = SEM_TYPE_STRUCT;
                tup->data.struct_type.is_tuple = BOOL_TRUE;
                for (item = expr->data.array_init.first_elem; item != NULL; item = item->next, idx += 1U) {
                    SemanticType *et = analyze_expression(analyzer, item->expression, NULL);
                    SemanticStructField *sf;
                    char nbuf[16];
                    if (et->kind == SEM_TYPE_COMPTIME_INT) et = analyzer->type_i32;
                    offset = align_up_u32(offset, et->align_bytes);
                    if (et->align_bytes > max_align) max_align = et->align_bytes;
                    sf = (SemanticStructField *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticStructField));
                    sprintf(nbuf, "%lu", (unsigned long)idx);
                    sf->name.data = memory_arena_duplicate_string(analyzer->arena, nbuf, strlen(nbuf));
                    sf->name.length = strlen(nbuf);
                    sf->field_type = et;
                    sf->byte_offset = offset;
                    offset += et->size_bytes;
                    if (ftail == NULL) tup->data.struct_type.first_field = sf;
                    else ftail->next = sf;
                    ftail = sf;
                    tup->data.struct_type.field_count += 1U;
                }
                tup->align_bytes = max_align;
                tup->size_bytes = align_up_u32(offset, max_align);
                result = tup;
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

static LabelAnalysisEntry *find_label_entry(SemanticAnalyzer *analyzer, StringSlice label) {
    LabelAnalysisEntry *curr;
    for (curr = analyzer->current_label; curr != NULL; curr = curr->parent) {
        if (string_slice_equals(curr->label, label)) {
            return curr;
        }
    }
    return NULL;
}

static void analyze_statement(SemanticAnalyzer *analyzer, Statement *stmt) {
    if (stmt == NULL) {
        return;
    }

    switch (stmt->kind) {
        case STMT_BLOCK: {
            Statement *curr;
            LabelAnalysisEntry lentry;
            bool_c89 has_label = (stmt->data.block.label.length > 0U);

            if (has_label) {
                lentry.label = stmt->data.block.label;
                lentry.is_block = BOOL_TRUE;
                lentry.result_type = analyzer->type_void;
                lentry.parent = analyzer->current_label;
                analyzer->current_label = &lentry;
            }
            push_scope(analyzer);
            for (curr = stmt->data.block.first_stmt; curr != NULL; curr = curr->next) {
                analyze_statement(analyzer, curr);
            }
            pop_scope(analyzer);
            if (has_label) {
                analyzer->current_label = lentry.parent;
            }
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
            {
                uint32_t_c89 explicit_align = 0U;
                if (stmt->data.var_decl.align_expr != NULL) {
                    int32_t_c89 aval = 0;
                    if (evaluate_constant_int(analyzer, stmt->data.var_decl.align_expr, &aval) && aval > 0) {
                        explicit_align = (uint32_t_c89)aval;
                    }
                }
                sym->stack_offset = allocate_local_storage_aligned(analyzer, declared_type, explicit_align);
            }
            if ((stmt->data.var_decl.is_const || stmt->data.var_decl.is_comptime) &&
                ((declared_type->kind == SEM_TYPE_INTEGER && declared_type->data.integer.bit_width <= 32U) ||
                 declared_type->kind == SEM_TYPE_COMPTIME_INT ||
                 declared_type->kind == SEM_TYPE_BOOL)) {
                int32_t_c89 cval;
                if (evaluate_constant_int(analyzer, stmt->data.var_decl.initializer, &cval)) {
                    if (declared_type->kind == SEM_TYPE_INTEGER &&
                        declared_type->data.integer.bit_width < 32U) {
                        uint32_t_c89 bits = declared_type->data.integer.bit_width;
                        uint32_t_c89 mask = (1U << bits) - 1U;
                        uint32_t_c89 uval = ((uint32_t_c89)cval) & mask;
                        if (declared_type->data.integer.is_signed &&
                            (uval & (1U << (bits - 1U))) != 0U) {
                            uval |= ~mask;
                        }
                        cval = (int32_t_c89)uval;
                    }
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

        case STMT_IF: {
            SemanticType *cond_type = analyze_expression(analyzer, stmt->data.if_stmt.condition,
                                                         stmt->data.if_stmt.has_capture ? NULL : analyzer->type_bool);
            if (!stmt->data.if_stmt.has_capture) {
                bool_c89 cval = BOOL_FALSE;
                if (evaluate_constant_bool(analyzer, stmt->data.if_stmt.condition, &cval)) {
                    stmt->data.if_stmt.comptime_known = BOOL_TRUE;
                    stmt->data.if_stmt.comptime_cond_value = cval;
                }
            }
            if (stmt->data.if_stmt.comptime_known) {
                if (stmt->data.if_stmt.comptime_cond_value) {
                    analyze_statement(analyzer, stmt->data.if_stmt.then_branch);
                } else if (stmt->data.if_stmt.else_branch != NULL) {
                    analyze_statement(analyzer, stmt->data.if_stmt.else_branch);
                }
                break;
            }
            if (stmt->data.if_stmt.has_capture) {
                SemanticType *cap_type = (cond_type->kind == SEM_TYPE_OPTIONAL)
                                             ? cond_type->data.optional_type.child_type
                                             : cond_type;
                SymbolEntry *csym;
                push_scope(analyzer);
                csym = define_symbol(analyzer, SYMBOL_LOCAL_VARIABLE,
                                     stmt->data.if_stmt.capture_name,
                                     cap_type, BOOL_TRUE, BOOL_FALSE,
                                     LINKAGE_INTERNAL, stmt->location);
                csym->stack_offset = allocate_local_storage(analyzer, cap_type);
                stmt->data.if_stmt.capture_symbol = csym;
                analyze_statement(analyzer, stmt->data.if_stmt.then_branch);
                pop_scope(analyzer);
            } else {
                analyze_statement(analyzer, stmt->data.if_stmt.then_branch);
            }
            if (stmt->data.if_stmt.else_branch != NULL) {
                analyze_statement(analyzer, stmt->data.if_stmt.else_branch);
            }
            break;
        }

        case STMT_WHILE: {
            if (stmt->data.while_stmt.is_inline) {
                Statement *outer_block;
                Statement *btail = NULL;
                uint32_t_c89 iters = 0U;

                outer_block = (Statement *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(Statement));
                outer_block->kind = STMT_BLOCK;
                outer_block->location = stmt->location;

                while (iters < 256U) {
                    ComptimeEvalState ct;
                    int32_t_c89 cond_val = 0;
                    Statement *iter_body;

                    memset(&ct, 0, sizeof(ct));
                    ct.analyzer = analyzer;
                    if (!ct_eval_expr(&ct, stmt->data.while_stmt.condition, &cond_val) || cond_val == 0) {
                        break;
                    }

                    iter_body = ast_clone_statement(analyzer->arena, stmt->data.while_stmt.body);
                    analyze_statement(analyzer, iter_body);
                    if (btail == NULL) outer_block->data.block.first_stmt = iter_body;
                    else btail->next = iter_body;
                    btail = iter_body;

                    /* Advance comptime continue statement (e.g., i += 1) */
                    if (stmt->data.while_stmt.continue_stmt != NULL &&
                        stmt->data.while_stmt.continue_stmt->kind == STMT_ASSIGNMENT &&
                        stmt->data.while_stmt.continue_stmt->data.assignment.target->kind == EXPR_IDENTIFIER) {
                        Statement *cs = stmt->data.while_stmt.continue_stmt;
                        SymbolEntry *csym = lookup_symbol(analyzer, cs->data.assignment.target->data.identifier.name);
                        int32_t_c89 rhs = 0;
                        memset(&ct, 0, sizeof(ct));
                        ct.analyzer = analyzer;
                        if (csym != NULL && csym->has_const_int_value &&
                            ct_eval_expr(&ct, cs->data.assignment.value, &rhs)) {
                            if (cs->data.assignment.op == ASSIGN_ADD) csym->const_int_value += rhs;
                            else if (cs->data.assignment.op == ASSIGN_SUBTRACT) csym->const_int_value -= rhs;
                            else if (cs->data.assignment.op == ASSIGN_SIMPLE) csym->const_int_value = rhs;
                        }
                    }
                    iters += 1U;
                }
                stmt->data.while_stmt.unrolled_block = outer_block;
                break;
            }
            {
            SemanticType *cond_type = analyze_expression(analyzer, stmt->data.while_stmt.condition,
                                                         stmt->data.while_stmt.has_capture ? NULL : analyzer->type_bool);
            LabelAnalysisEntry lentry;
            bool_c89 has_label = (stmt->data.while_stmt.label.length > 0U);

            if (has_label) {
                lentry.label = stmt->data.while_stmt.label;
                lentry.is_block = BOOL_FALSE;
                lentry.result_type = analyzer->type_void;
                lentry.parent = analyzer->current_label;
                analyzer->current_label = &lentry;
            }
            analyzer->loop_depth += 1U;
            if (stmt->data.while_stmt.has_capture) {
                SemanticType *cap_type = (cond_type->kind == SEM_TYPE_OPTIONAL)
                                             ? cond_type->data.optional_type.child_type
                                             : cond_type;
                SymbolEntry *csym;
                push_scope(analyzer);
                csym = define_symbol(analyzer, SYMBOL_LOCAL_VARIABLE,
                                     stmt->data.while_stmt.capture_name,
                                     cap_type, BOOL_TRUE, BOOL_FALSE,
                                     LINKAGE_INTERNAL, stmt->location);
                csym->stack_offset = allocate_local_storage(analyzer, cap_type);
                stmt->data.while_stmt.capture_symbol = csym;
                analyze_statement(analyzer, stmt->data.while_stmt.body);
                if (stmt->data.while_stmt.continue_stmt != NULL) {
                    analyze_statement(analyzer, stmt->data.while_stmt.continue_stmt);
                }
                pop_scope(analyzer);
            } else {
                analyze_statement(analyzer, stmt->data.while_stmt.body);
                if (stmt->data.while_stmt.continue_stmt != NULL) {
                    analyze_statement(analyzer, stmt->data.while_stmt.continue_stmt);
                }
            }
            analyzer->loop_depth -= 1U;
            if (has_label) {
                analyzer->current_label = lentry.parent;
            }
            }
            break;
        }

        case STMT_FOR: {
            SemanticType *elem_type = analyzer->type_u32;
            LabelAnalysisEntry lentry;
            bool_c89 has_label = (stmt->data.for_stmt.label.length > 0U);

            /* Compile-time unrolling for inline for (start..end) |i| body */
            if (stmt->data.for_stmt.is_inline && stmt->data.for_stmt.is_range) {
                int32_t_c89 start_v = 0;
                int32_t_c89 end_v = 0;
                if (evaluate_constant_int(analyzer, stmt->data.for_stmt.iterable, &start_v) &&
                    evaluate_constant_int(analyzer, stmt->data.for_stmt.range_end, &end_v) &&
                    end_v >= start_v && (end_v - start_v) <= 256) {
                    Statement *outer_block;
                    Statement *btail = NULL;
                    int32_t_c89 k;

                    outer_block = (Statement *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(Statement));
                    outer_block->kind = STMT_BLOCK;
                    outer_block->location = stmt->location;

                    for (k = start_v; k < end_v; k += 1) {
                        Statement *iter_block;
                        Statement *iter_body = ast_clone_statement(analyzer->arena, stmt->data.for_stmt.body);
                        iter_block = (Statement *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(Statement));
                        iter_block->kind = STMT_BLOCK;
                        iter_block->location = stmt->location;

                        if (!string_slice_equals_cstr(stmt->data.for_stmt.elem_capture, "_")) {
                            Statement *vdecl;
                            Expression *lit;
                            lit = (Expression *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(Expression));
                            lit->kind = EXPR_INTEGER_LITERAL;
                            lit->location = stmt->location;
                            lit->data.integer_literal.value_lo = (uint32_t_c89)k;

                            vdecl = (Statement *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(Statement));
                            vdecl->kind = STMT_VARIABLE_DECL;
                            vdecl->location = stmt->location;
                            vdecl->data.var_decl.is_const = BOOL_TRUE;
                            vdecl->data.var_decl.name = stmt->data.for_stmt.elem_capture;
                            vdecl->data.var_decl.initializer = lit;
                            vdecl->next = iter_body;
                            iter_block->data.block.first_stmt = vdecl;
                        } else {
                            iter_block->data.block.first_stmt = iter_body;
                        }

                        if (btail == NULL) outer_block->data.block.first_stmt = iter_block;
                        else btail->next = iter_block;
                        btail = iter_block;
                    }
                    analyze_statement(analyzer, outer_block);
                    stmt->data.for_stmt.unrolled_block = outer_block;
                    break;
                }
                diagnostic_report_error(analyzer->diagnostics, stmt->location,
                                        "inline for requires compile-time integer range");
                break;
            }

            if (stmt->data.for_stmt.is_range) {
                (void)analyze_expression(analyzer, stmt->data.for_stmt.iterable, analyzer->type_u32);
                (void)analyze_expression(analyzer, stmt->data.for_stmt.range_end, analyzer->type_u32);
                elem_type = analyzer->type_u32;
            } else {
                SemanticType *iter_type = analyze_expression(analyzer, stmt->data.for_stmt.iterable, NULL);
                if (iter_type->kind == SEM_TYPE_ARRAY) {
                    elem_type = iter_type->data.array.element_type;
                } else if (iter_type->kind == SEM_TYPE_SLICE) {
                    elem_type = iter_type->data.slice.element_type;
                } else {
                    diagnostic_report_error(analyzer->diagnostics, stmt->location,
                                            "for loop requires a range, array, or slice");
                }
            }

            if (stmt->data.for_stmt.has_index_range && stmt->data.for_stmt.index_start != NULL) {
                (void)analyze_expression(analyzer, stmt->data.for_stmt.index_start, analyzer->type_u32);
            }

            stmt->data.for_stmt.loop_counter_offset = allocate_raw_word(analyzer);
            stmt->data.for_stmt.loop_limit_offset = allocate_raw_word(analyzer);
            stmt->data.for_stmt.loop_ptr_offset = allocate_raw_word(analyzer);

            if (has_label) {
                lentry.label = stmt->data.for_stmt.label;
                lentry.is_block = BOOL_FALSE;
                lentry.result_type = analyzer->type_void;
                lentry.parent = analyzer->current_label;
                analyzer->current_label = &lentry;
            }

            push_scope(analyzer);
            if (!string_slice_equals_cstr(stmt->data.for_stmt.elem_capture, "_")) {
                SemanticType *cap_type = stmt->data.for_stmt.elem_is_ptr
                                             ? make_pointer_type(analyzer->arena, POINTER_SINGLE,
                                                                 BOOL_FALSE, BOOL_FALSE, elem_type)
                                             : elem_type;
                SymbolEntry *esym = define_symbol(analyzer, SYMBOL_LOCAL_VARIABLE,
                                                  stmt->data.for_stmt.elem_capture,
                                                  cap_type, BOOL_TRUE, BOOL_FALSE,
                                                  LINKAGE_INTERNAL, stmt->location);
                esym->stack_offset = allocate_local_storage(analyzer, cap_type);
                stmt->data.for_stmt.elem_symbol = esym;
            }
            if (stmt->data.for_stmt.has_index_capture &&
                !string_slice_equals_cstr(stmt->data.for_stmt.index_capture, "_")) {
                SymbolEntry *isym = define_symbol(analyzer, SYMBOL_LOCAL_VARIABLE,
                                                  stmt->data.for_stmt.index_capture,
                                                  analyzer->type_u32, BOOL_TRUE, BOOL_FALSE,
                                                  LINKAGE_INTERNAL, stmt->location);
                isym->stack_offset = allocate_local_storage(analyzer, analyzer->type_u32);
                stmt->data.for_stmt.index_symbol = isym;
            }

            analyzer->loop_depth += 1U;
            analyze_statement(analyzer, stmt->data.for_stmt.body);
            analyzer->loop_depth -= 1U;
            pop_scope(analyzer);

            if (has_label) {
                analyzer->current_label = lentry.parent;
            }
            break;
        }

        case STMT_RETURN:
            if (stmt->data.return_stmt.value != NULL) {
                (void)analyze_expression(analyzer, stmt->data.return_stmt.value,
                                         analyzer->current_return_type);
            }
            break;

        case STMT_BREAK: {
            if (stmt->data.break_stmt.target_label.length > 0U) {
                LabelAnalysisEntry *le = find_label_entry(analyzer, stmt->data.break_stmt.target_label);
                if (le == NULL) {
                    diagnostic_report_error_with_slice(analyzer->diagnostics, stmt->location,
                                                       "unknown break label",
                                                       stmt->data.break_stmt.target_label);
                } else if (stmt->data.break_stmt.value != NULL) {
                    SemanticType *vt = analyze_expression(analyzer, stmt->data.break_stmt.value,
                                                          (le->result_type->kind != SEM_TYPE_VOID)
                                                              ? le->result_type
                                                              : NULL);
                    if (le->result_type->kind == SEM_TYPE_VOID ||
                        le->result_type->kind == SEM_TYPE_COMPTIME_INT) {
                        le->result_type = (vt->kind == SEM_TYPE_COMPTIME_INT) ? analyzer->type_i32 : vt;
                    }
                }
            } else if (analyzer->loop_depth == 0U) {
                diagnostic_report_error(analyzer->diagnostics, stmt->location,
                                        "break statement outside of loop");
            }
            break;
        }

        case STMT_CONTINUE:
            if (stmt->data.continue_stmt.target_label.length > 0U) {
                if (find_label_entry(analyzer, stmt->data.continue_stmt.target_label) == NULL) {
                    diagnostic_report_error_with_slice(analyzer->diagnostics, stmt->location,
                                                       "unknown continue label",
                                                       stmt->data.continue_stmt.target_label);
                }
            } else if (analyzer->loop_depth == 0U) {
                diagnostic_report_error(analyzer->diagnostics, stmt->location,
                                        "continue statement outside of loop");
            }
            break;

        case STMT_DEFER:
        case STMT_ERRDEFER:
        case STMT_COMPTIME:
            analyze_statement(analyzer, stmt->data.defer_stmt.deferred_stmt);
            break;
    }
}

/* --------------------------------------------------------------------------
 * Function body & struct method registration
 * -------------------------------------------------------------------------- */

static void analyze_function_body(SemanticAnalyzer *analyzer, Declaration *decl) {
    ParameterDecl *param;
    uint32_t_c89 gpr_index = 0U;
    uint32_t_c89 fpr_index = 0U;
    SemanticType *saved_container = analyzer->current_container_type;

    if (decl->data.function.body == NULL || decl->data.function.body_analyzed) {
        return;
    }
    decl->data.function.body_analyzed = BOOL_TRUE;
    if (decl->data.function.owner_container_type != NULL) {
        analyzer->current_container_type = decl->data.function.owner_container_type;
    }

    analyzer->current_return_type = decl->resolved_symbol->type->data.function.return_type;
    analyzer->current_local_bytes = 0;
    analyzer->loop_depth = 0U;
    analyzer->current_label = NULL;
    decl->data.function.sret_slot_offset = -1;

    /* Reserve hidden sret pointer in r3 for struct/union/array/vector/128-bit returns */
    if (analyzer->current_return_type != NULL &&
        (analyzer->current_return_type->kind == SEM_TYPE_STRUCT ||
         analyzer->current_return_type->kind == SEM_TYPE_UNION ||
         analyzer->current_return_type->kind == SEM_TYPE_ARRAY ||
         analyzer->current_return_type->kind == SEM_TYPE_VECTOR ||
         (analyzer->current_return_type->kind == SEM_TYPE_INTEGER &&
          analyzer->current_return_type->data.integer.bit_width > 64U))) {
        decl->data.function.sret_slot_offset = allocate_raw_word(analyzer);
        gpr_index = 1U;
    }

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
        psym->stack_offset = allocate_local_storage(analyzer, ptype);
        param->resolved_symbol = psym;

        if (ptype->kind == SEM_TYPE_FLOAT) {
            psym->param_index = fpr_index;
            fpr_index += 1U;
            gpr_index += (ptype->data.float_type.bit_width == 64U) ? 2U : 1U;
        } else if ((ptype->kind == SEM_TYPE_STRUCT ||
                    ptype->kind == SEM_TYPE_UNION ||
                    ptype->kind == SEM_TYPE_ARRAY) && ptype->size_bytes > 4U) {
            psym->param_index = gpr_index;
            gpr_index += (ptype->size_bytes + 3U) / 4U;
        } else if (ptype->kind == SEM_TYPE_SLICE ||
                   ptype->kind == SEM_TYPE_ERROR_UNION ||
                   (ptype->kind == SEM_TYPE_INTEGER && ptype->data.integer.bit_width == 64U) ||
                   (ptype->kind == SEM_TYPE_OPTIONAL && !ptype->data.optional_type.is_null_pointer_opt)) {
            psym->param_index = gpr_index;
            gpr_index += 2U;
        } else {
            psym->param_index = gpr_index;
            gpr_index += 1U;
        }
    }

    analyze_statement(analyzer, decl->data.function.body);
    pop_scope(analyzer);
    analyzer->current_container_type = saved_container;

    decl->data.function.local_frame_bytes =
        (int32_t_c89)align_up_u32((uint32_t_c89)analyzer->current_local_bytes, 16U);
}

static void register_struct_methods(SemanticAnalyzer *analyzer,
                                    StringSlice struct_name,
                                    TypeExpression *type_expr,
                                    SemanticType *struct_type) {
    Declaration *member;
    SemanticMethodEntry *mtail = NULL;
    SemanticType *saved_container = analyzer->current_container_type;

    analyzer->current_container_type = struct_type;
    struct_type->data.struct_type.struct_name = struct_name;

    for (member = type_expr->data.struct_type.first_decl; member != NULL; member = member->next) {
        if (member->kind == DECL_TYPE_ALIAS) {
            SemanticType *mt = resolve_type_expression(analyzer, member->data.type_alias.aliased_type);
            member->resolved_symbol = define_symbol(analyzer, SYMBOL_TYPE, member->name, mt,
                                                    BOOL_TRUE, member->is_public, member->linkage, member->location);
        } else if (member->kind == DECL_VARIABLE && member->data.variable.is_const &&
                   member->data.variable.initializer != NULL &&
                   member->data.variable.initializer->kind == EXPR_BUILTIN_CALL &&
                   string_slice_equals_cstr(member->data.variable.initializer->data.builtin_call.builtin_name, "@This")) {
            member->resolved_symbol = define_symbol(analyzer, SYMBOL_TYPE, member->name, struct_type,
                                                    BOOL_TRUE, member->is_public, member->linkage, member->location);
        }
    }

    for (member = type_expr->data.struct_type.first_decl; member != NULL; ) {
        Declaration *next_member = member->next;
        if (member->kind == DECL_FUNCTION) {
            SemanticType *fn_type = build_function_signature_type(analyzer, member);
            SymbolEntry *sym;
            SemanticMethodEntry *mentry;

            member->emitted_name = mangle_two_names(analyzer->arena, struct_name, member->name);
            member->data.function.owner_container_type = struct_type;

            sym = (SymbolEntry *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SymbolEntry));
            sym->kind = SYMBOL_FUNCTION;
            sym->name = member->name;
            sym->emitted_name = member->emitted_name;
            sym->type = fn_type;
            sym->is_const = BOOL_TRUE;
            sym->is_public = member->is_public;
            sym->linkage = member->linkage;
            sym->location = member->location;
            member->resolved_symbol = sym;

            mentry = (SemanticMethodEntry *)memory_arena_allocate_zeroed(analyzer->arena,
                                                                         sizeof(SemanticMethodEntry));
            mentry->name = member->name;
            mentry->function_symbol = sym;
            mentry->function_decl = member;

            if (mtail == NULL) {
                struct_type->data.struct_type.first_method = mentry;
            } else {
                mtail->next = mentry;
            }
            mtail = mentry;

            queue_extra_declaration(analyzer, member);
        }
        member = next_member;
    }
    analyzer->current_container_type = saved_container;
}

/* --------------------------------------------------------------------------
 * Translation unit analysis (two-pass)
 * -------------------------------------------------------------------------- */

void semantic_analyzer_analyze_unit(SemanticAnalyzer *analyzer,
                                    TranslationUnit *unit) {
    Declaration *decl;
    Declaration *last_decl = NULL;

    analyzer->current_file_path = unit->file_path;

    /* Pass 1a: Register @import modules, generic functions, and type aliases */
    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        last_decl = decl;
        if (decl->kind == DECL_FUNCTION && decl->data.function.has_comptime_params) {
            SymbolEntry *gsym = define_symbol(analyzer, SYMBOL_GENERIC_FUNCTION, decl->name,
                                              analyzer->type_type, BOOL_TRUE, decl->is_public,
                                              decl->linkage, decl->location);
            gsym->generic_decl = decl;
            decl->resolved_symbol = gsym;
        } else if (decl->kind == DECL_VARIABLE && decl->data.variable.is_const &&
                   decl->data.variable.initializer != NULL &&
                   decl->data.variable.initializer->kind == EXPR_BUILTIN_CALL &&
                   string_slice_equals_cstr(decl->data.variable.initializer->data.builtin_call.builtin_name, "@import")) {
            SemanticType *mtype = analyze_expression(analyzer, decl->data.variable.initializer, NULL);
            decl->resolved_symbol = define_symbol(analyzer, SYMBOL_MODULE, decl->name, mtype,
                                                  BOOL_TRUE, decl->is_public, decl->linkage, decl->location);
        }
    }

    /* Pre-register top-level compile-time integer constants before struct/array resolution */
    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_VARIABLE && decl->resolved_symbol == NULL &&
            decl->data.variable.is_const && decl->data.variable.initializer != NULL) {
            SemanticType *vtype = NULL;
            int32_t_c89 cval = 0;
            if (decl->data.variable.type_expr != NULL) {
                if (decl->data.variable.type_expr->kind == TYPE_EXPR_NAMED) {
                    vtype = lookup_builtin_type(analyzer, decl->data.variable.type_expr->data.named.name);
                }
            } else {
                vtype = analyzer->type_comptime_int;
            }
            if (vtype != NULL &&
                ((vtype->kind == SEM_TYPE_INTEGER && vtype->data.integer.bit_width <= 32U) ||
                 vtype->kind == SEM_TYPE_COMPTIME_INT) &&
                evaluate_constant_int(analyzer, decl->data.variable.initializer, &cval)) {
                SymbolEntry *sym = define_symbol(analyzer, SYMBOL_GLOBAL_VARIABLE, decl->name, vtype,
                                                 BOOL_TRUE, decl->is_public, decl->linkage, decl->location);
                sym->has_const_int_value = BOOL_TRUE;
                sym->const_int_value = cval;
                decl->resolved_symbol = sym;
            }
        }
    }

    /* Pass 1b: Register top-level type aliases (including generic type instantiations const P = Pair(i32);) */
    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_TYPE_ALIAS) {
            SemanticType *type = resolve_type_expression(analyzer, decl->data.type_alias.aliased_type);
            decl->resolved_symbol = define_symbol(analyzer, SYMBOL_TYPE, decl->name, type,
                                                  BOOL_TRUE, decl->is_public, decl->linkage, decl->location);
        } else if (decl->kind == DECL_VARIABLE && decl->data.variable.is_const &&
                   decl->resolved_symbol == NULL &&
                   decl->data.variable.initializer != NULL &&
                   decl->data.variable.initializer->kind == EXPR_CALL &&
                   decl->data.variable.initializer->data.call.callee->kind == EXPR_IDENTIFIER) {
            SymbolEntry *gsym = lookup_symbol(analyzer, decl->data.variable.initializer->data.call.callee->data.identifier.name);
            if (gsym != NULL && gsym->kind == SYMBOL_GENERIC_FUNCTION &&
                gsym->generic_decl->data.function.return_type->kind == TYPE_EXPR_NAMED &&
                string_slice_equals_cstr(gsym->generic_decl->data.function.return_type->data.named.name, "type")) {
                SemanticType *gtype = instantiate_generic_type(analyzer, gsym,
                                                               decl->data.variable.initializer->data.call.first_arg,
                                                               decl->location);
                decl->resolved_symbol = define_symbol(analyzer, SYMBOL_TYPE, decl->name, gtype,
                                                      BOOL_TRUE, decl->is_public, decl->linkage, decl->location);
            }
        }
    }

    /* Pass 1c: Register struct and opaque methods */
    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_TYPE_ALIAS &&
            decl->data.type_alias.aliased_type->kind == TYPE_EXPR_STRUCT) {
            register_struct_methods(analyzer, decl->name,
                                    decl->data.type_alias.aliased_type,
                                    decl->resolved_symbol->type);
        } else if (decl->kind == DECL_TYPE_ALIAS &&
                   decl->data.type_alias.aliased_type->kind == TYPE_EXPR_OPAQUE) {
            TypeExpression *ote = decl->data.type_alias.aliased_type;
            SemanticType *otype = decl->resolved_symbol->type;
            Declaration *member;
            SemanticMethodEntry *mtail = NULL;
            SemanticType *saved_container = analyzer->current_container_type;
            analyzer->current_container_type = otype;
            otype->data.opaque_type.opaque_name = decl->name;
            for (member = ote->data.opaque_type.first_decl; member != NULL; ) {
                Declaration *next_m = member->next;
                if (member->kind == DECL_FUNCTION) {
                    SemanticType *fn_type = build_function_signature_type(analyzer, member);
                    SymbolEntry *sym = (SymbolEntry *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SymbolEntry));
                    SemanticMethodEntry *mentry = (SemanticMethodEntry *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticMethodEntry));
                    member->emitted_name = mangle_two_names(analyzer->arena, decl->name, member->name);
                    sym->kind = SYMBOL_FUNCTION;
                    sym->name = member->name;
                    sym->emitted_name = member->emitted_name;
                    sym->type = fn_type;
                    sym->is_const = BOOL_TRUE;
                    sym->is_public = member->is_public;
                    sym->linkage = member->linkage;
                    sym->location = member->location;
                    member->resolved_symbol = sym;
                    mentry->name = member->name;
                    mentry->function_symbol = sym;
                    mentry->function_decl = member;
                    if (mtail == NULL) otype->data.opaque_type.first_method = mentry;
                    else mtail->next = mentry;
                    mtail = mentry;
                    queue_extra_declaration(analyzer, member);
                }
                member = next_m;
            }
            analyzer->current_container_type = saved_container;
        }
    }

    /* Pass 1d: Register non-generic functions and global variables */
    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->resolved_symbol != NULL) {
            continue;
        }
        if (decl->kind == DECL_TEST) {
            char tname_buf[32];
            SemanticType *fn_type;
            SymbolEntry *tsym;

            sprintf(tname_buf, "zig_test_%lu", (unsigned long)analyzer->next_test_id);
            analyzer->next_test_id += 1U;
            decl->emitted_name.data = memory_arena_duplicate_string(analyzer->arena, tname_buf, strlen(tname_buf));
            decl->emitted_name.length = strlen(tname_buf);

            fn_type = (SemanticType *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SemanticType));
            fn_type->kind = SEM_TYPE_FUNCTION;
            fn_type->size_bytes = 4U;
            fn_type->align_bytes = 4U;
            fn_type->data.function.return_type = make_error_union_type(analyzer->arena,
                                                                       analyzer->type_error_set,
                                                                       analyzer->type_void);
            tsym = (SymbolEntry *)memory_arena_allocate_zeroed(analyzer->arena, sizeof(SymbolEntry));
            tsym->kind = SYMBOL_FUNCTION;
            tsym->name = decl->name;
            tsym->emitted_name = decl->emitted_name;
            tsym->type = fn_type;
            decl->resolved_symbol = tsym;
            continue;
        }
        if (decl->kind == DECL_FUNCTION) {
            SemanticType *fn_type = build_function_signature_type(analyzer, decl);
            decl->resolved_symbol = define_symbol(analyzer, SYMBOL_FUNCTION, decl->name, fn_type,
                                                  BOOL_TRUE, decl->is_public, decl->linkage, decl->location);
            decl->resolved_symbol->generic_decl = decl;
        } else if (decl->kind == DECL_VARIABLE) {
            SemanticType *vtype = NULL;
            SemanticType *itype = NULL;
            SymbolEntry *sym;
            if (decl->resolved_symbol != NULL) {
                continue;
            }

            if (decl->data.variable.type_expr != NULL) {
                vtype = resolve_type_expression(analyzer, decl->data.variable.type_expr);
            }
            if (decl->data.variable.initializer != NULL) {
                itype = analyze_expression(analyzer, decl->data.variable.initializer, vtype);
            }
            if (vtype == NULL) {
                vtype = (itype != NULL && itype->kind != SEM_TYPE_COMPTIME_INT) ? itype : analyzer->type_i32;
            }

            sym = define_symbol(analyzer, SYMBOL_GLOBAL_VARIABLE, decl->name, vtype,
                                decl->data.variable.is_const, decl->is_public, decl->linkage, decl->location);
            if (decl->data.variable.is_const && decl->data.variable.initializer != NULL &&
                ((vtype->kind == SEM_TYPE_INTEGER && vtype->data.integer.bit_width <= 32U) ||
                 vtype->kind == SEM_TYPE_COMPTIME_INT ||
                 vtype->kind == SEM_TYPE_BOOL)) {
                int32_t_c89 cval;
                if (evaluate_constant_int(analyzer, decl->data.variable.initializer, &cval)) {
                    sym->has_const_int_value = BOOL_TRUE;
                    sym->const_int_value = cval;
                }
            }
            decl->resolved_symbol = sym;
        }
    }

    /* Pass 2: Analyze all top-level, test, and struct method bodies */
    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        if ((decl->kind == DECL_FUNCTION || decl->kind == DECL_TEST) &&
            !decl->data.function.has_comptime_params &&
            decl->data.function.body != NULL) {
            analyze_function_body(analyzer, decl);
        }
    }
    for (decl = analyzer->first_extra_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_FUNCTION && !decl->data.function.has_comptime_params &&
            decl->data.function.body != NULL && !decl->data.function.body_analyzed &&
            decl->resolved_symbol != NULL) {
            analyze_function_body(analyzer, decl);
        }
    }

    /* Append all extra declarations (struct methods, imported modules, generic instances) to unit */
    if (analyzer->first_extra_decl != NULL) {
        if (last_decl != NULL) {
            last_decl->next = analyzer->first_extra_decl;
        } else {
            unit->first_decl = analyzer->first_extra_decl;
        }
    }
}
