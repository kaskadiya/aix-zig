#include "powerpc_emitter.h"
#include "symbol_table.h"
#include "type_system.h"

#include <string.h>

/*
 * AIX 32-bit PowerPC stack frame layout:
 *   0..23(1)   : linkage area (back chain, CR, LR, reserved, reserved, TOC)
 *   24..55(1)  : outgoing parameter save area for r3..r10 (8 words)
 *   56..87(1)  : outgoing stack arguments 9..16 (8 words)
 *   88..(1)    : local variables, then expression temporary stack
 */
#define AIX_CALLER_STACK_ARG_OFFSET 56
#define AIX_LOCAL_BASE_OFFSET       88
#define TEMP_STACK_SLOT_COUNT       96
#define TEMP_STACK_BYTES            (TEMP_STACK_SLOT_COUNT * 4)

/* --------------------------------------------------------------------------
 * Forward declarations
 * -------------------------------------------------------------------------- */

static void emit_expression(PowerPcEmitter *emitter, Expression *expr);
static void emit_expression_as_type(PowerPcEmitter *emitter,
                                    Expression *expr,
                                    const SemanticType *target_type);
static void emit_lvalue_address(PowerPcEmitter *emitter, Expression *expr);
static void emit_statement(PowerPcEmitter *emitter, Statement *stmt);
static void emit_active_defers(PowerPcEmitter *emitter,
                               DeferEntry *stop_at,
                               bool_c89 include_errdefers);

/* --------------------------------------------------------------------------
 * Utilities
 * -------------------------------------------------------------------------- */

static uint32_t_c89 allocate_label(PowerPcEmitter *emitter) {
    uint32_t_c89 id = emitter->next_label_id;
    emitter->next_label_id += 1U;
    return id;
}

static uint32_t_c89 intern_string_literal(PowerPcEmitter *emitter,
                                          const char *bytes,
                                          size_t length) {
    StringPoolEntry *entry;

    entry = (StringPoolEntry *)memory_arena_allocate_zeroed(emitter->arena,
                                                            sizeof(StringPoolEntry));
    entry->id = emitter->next_string_id;
    emitter->next_string_id += 1U;
    entry->bytes = bytes;
    entry->length = length;

    if (emitter->first_string == NULL) {
        emitter->first_string = entry;
    } else {
        emitter->last_string->next = entry;
    }
    emitter->last_string = entry;
    return entry->id;
}

static void intern_function_toc(PowerPcEmitter *emitter, StringSlice emitted_name) {
    FunctionTocEntry *entry;

    for (entry = emitter->first_fn_toc; entry != NULL; entry = entry->next) {
        if (string_slice_equals(entry->emitted_name, emitted_name)) {
            return;
        }
    }
    entry = (FunctionTocEntry *)memory_arena_allocate_zeroed(emitter->arena,
                                                             sizeof(FunctionTocEntry));
    entry->emitted_name = emitted_name;
    entry->next = emitter->first_fn_toc;
    emitter->first_fn_toc = entry;
}

static bool_c89 type_is_two_word(const SemanticType *type) {
    if (type == NULL) {
        return BOOL_FALSE;
    }
    if (type->kind == SEM_TYPE_SLICE || type->kind == SEM_TYPE_ERROR_UNION) {
        return BOOL_TRUE;
    }
    if (type->kind == SEM_TYPE_OPTIONAL && !type->data.optional_type.is_null_pointer_opt) {
        return BOOL_TRUE;
    }
    return BOOL_FALSE;
}

static bool_c89 type_is_signed_int(const SemanticType *type) {
    if (type == NULL) {
        return BOOL_TRUE;
    }
    if (type->kind == SEM_TYPE_INTEGER) {
        return type->data.integer.is_signed;
    }
    if (type->kind == SEM_TYPE_ENUM && type->data.enum_type.backing_type != NULL) {
        return type_is_signed_int(type->data.enum_type.backing_type);
    }
    return BOOL_TRUE;
}

static void emit_load_immediate(PowerPcEmitter *emitter, int reg, int32_t_c89 value) {
    if (value >= -32768 && value <= 32767) {
        fprintf(emitter->output, "    li %d, %ld\n", reg, (long)value);
    } else {
        uint32_t_c89 uval = (uint32_t_c89)value;
        uint32_t_c89 hi = (uval >> 16) & 0xFFFFU;
        uint32_t_c89 lo = uval & 0xFFFFU;
        fprintf(emitter->output, "    lis %d, %lu\n", reg, (unsigned long)hi);
        if (lo != 0U) {
            fprintf(emitter->output, "    ori %d, %d, %lu\n", reg, reg, (unsigned long)lo);
        }
    }
}

static void emit_push_reg(PowerPcEmitter *emitter, int reg) {
    int32_t_c89 offset = emitter->temp_base_offset + emitter->temp_depth * 4;
    if (emitter->temp_depth >= TEMP_STACK_SLOT_COUNT) {
        SourceLocation loc;
        loc.file_path = "<codegen>";
        loc.line_number = 0;
        loc.column_number = 0;
        diagnostic_report_error(emitter->diagnostics, loc,
                                "expression temporary stack overflow");
        return;
    }
    fprintf(emitter->output, "    stw %d, %ld(31)\n", reg, (long)offset);
    emitter->temp_depth += 1;
}

static void emit_push_r3(PowerPcEmitter *emitter) {
    emit_push_reg(emitter, 3);
}

static void emit_pop_into(PowerPcEmitter *emitter, int reg) {
    int32_t_c89 offset;
    emitter->temp_depth -= 1;
    offset = emitter->temp_base_offset + emitter->temp_depth * 4;
    fprintf(emitter->output, "    lwz %d, %ld(31)\n", reg, (long)offset);
}

static void emit_load_from_addr_reg(PowerPcEmitter *emitter,
                                    int dest_reg,
                                    int addr_reg,
                                    int32_t_c89 disp,
                                    const SemanticType *type) {
    uint32_t_c89 size = (type != NULL) ? type->size_bytes : 4U;

    if (type_is_two_word(type)) {
        if (dest_reg == addr_reg) {
            fprintf(emitter->output, "    mr 11, %d\n", addr_reg);
            fprintf(emitter->output, "    lwz %d, %ld(11)\n", dest_reg, (long)disp);
            fprintf(emitter->output, "    lwz %d, %ld(11)\n", dest_reg + 1, (long)(disp + 4));
        } else {
            fprintf(emitter->output, "    lwz %d, %ld(%d)\n", dest_reg, (long)disp, addr_reg);
            fprintf(emitter->output, "    lwz %d, %ld(%d)\n", dest_reg + 1, (long)(disp + 4), addr_reg);
        }
        return;
    }

    if (size == 1U) {
        fprintf(emitter->output, "    lbz %d, %ld(%d)\n", dest_reg, (long)disp, addr_reg);
        if (type != NULL && type->kind == SEM_TYPE_INTEGER && type->data.integer.is_signed) {
            fprintf(emitter->output, "    extsb %d, %d\n", dest_reg, dest_reg);
        }
    } else if (size == 2U) {
        if (type != NULL && type->kind == SEM_TYPE_INTEGER && type->data.integer.is_signed) {
            fprintf(emitter->output, "    lha %d, %ld(%d)\n", dest_reg, (long)disp, addr_reg);
        } else {
            fprintf(emitter->output, "    lhz %d, %ld(%d)\n", dest_reg, (long)disp, addr_reg);
        }
    } else {
        fprintf(emitter->output, "    lwz %d, %ld(%d)\n", dest_reg, (long)disp, addr_reg);
    }
}

static void emit_store_to_addr_reg(PowerPcEmitter *emitter,
                                   int val_reg,
                                   int addr_reg,
                                   int32_t_c89 disp,
                                   const SemanticType *type) {
    uint32_t_c89 size = (type != NULL) ? type->size_bytes : 4U;

    if (type_is_two_word(type)) {
        fprintf(emitter->output, "    stw %d, %ld(%d)\n", val_reg, (long)disp, addr_reg);
        fprintf(emitter->output, "    stw %d, %ld(%d)\n", val_reg + 1, (long)(disp + 4), addr_reg);
        return;
    }

    if (size == 1U) {
        fprintf(emitter->output, "    stb %d, %ld(%d)\n", val_reg, (long)disp, addr_reg);
    } else if (size == 2U) {
        fprintf(emitter->output, "    sth %d, %ld(%d)\n", val_reg, (long)disp, addr_reg);
    } else {
        fprintf(emitter->output, "    stw %d, %ld(%d)\n", val_reg, (long)disp, addr_reg);
    }
}

static void emit_copy_bytes(PowerPcEmitter *emitter,
                            int dst_addr_reg,
                            int src_addr_reg,
                            uint32_t_c89 byte_count) {
    uint32_t_c89 offset = 0U;

    while (offset + 4U <= byte_count) {
        fprintf(emitter->output, "    lwz 5, %lu(%d)\n", (unsigned long)offset, src_addr_reg);
        fprintf(emitter->output, "    stw 5, %lu(%d)\n", (unsigned long)offset, dst_addr_reg);
        offset += 4U;
    }
    while (offset < byte_count) {
        fprintf(emitter->output, "    lbz 5, %lu(%d)\n", (unsigned long)offset, src_addr_reg);
        fprintf(emitter->output, "    stb 5, %lu(%d)\n", (unsigned long)offset, dst_addr_reg);
        offset += 1U;
    }
}

static void emit_symbol_address(PowerPcEmitter *emitter, SymbolEntry *sym, int dest_reg) {
    if (sym == NULL) {
        emit_load_immediate(emitter, dest_reg, 0);
        return;
    }
    if (sym->kind == SYMBOL_LOCAL_VARIABLE || sym->kind == SYMBOL_PARAMETER) {
        int32_t_c89 offset = AIX_LOCAL_BASE_OFFSET + sym->stack_offset;
        fprintf(emitter->output, "    addi %d, 31, %ld\n", dest_reg, (long)offset);
    } else if (sym->kind == SYMBOL_GLOBAL_VARIABLE) {
        fprintf(emitter->output, "    lwz %d, T_g_%.*s(2)\n",
                dest_reg, (int)sym->name.length, sym->name.data);
    } else if (sym->kind == SYMBOL_FUNCTION) {
        intern_function_toc(emitter, sym->emitted_name);
        fprintf(emitter->output, "    lwz %d, T_fn_%.*s(2)\n",
                dest_reg, (int)sym->emitted_name.length, sym->emitted_name.data);
    } else {
        emit_load_immediate(emitter, dest_reg, 0);
    }
}

/* --------------------------------------------------------------------------
 * L-value address emission (result address in r3)
 * -------------------------------------------------------------------------- */

static void emit_lvalue_address(PowerPcEmitter *emitter, Expression *expr) {
    switch (expr->kind) {
        case EXPR_IDENTIFIER:
            emit_symbol_address(emitter, expr->data.identifier.resolved_symbol, 3);
            break;

        case EXPR_DEREFERENCE:
            emit_expression(emitter, expr->data.dereference.operand);
            break;

        case EXPR_INDEX: {
            SemanticType *base_type = expr->data.index_access.base->resolved_type;
            uint32_t_c89 elem_size = 4U;

            if (base_type != NULL && base_type->kind == SEM_TYPE_ARRAY) {
                elem_size = base_type->data.array.element_type->size_bytes;
                emit_lvalue_address(emitter, expr->data.index_access.base);
            } else if (base_type != NULL && base_type->kind == SEM_TYPE_POINTER) {
                elem_size = base_type->data.pointer.element_type->size_bytes;
                emit_expression(emitter, expr->data.index_access.base);
            } else if (base_type != NULL && base_type->kind == SEM_TYPE_SLICE) {
                elem_size = base_type->data.slice.element_type->size_bytes;
                emit_expression(emitter, expr->data.index_access.base);
                /* r3 already holds slice.ptr */
            }
            emit_push_r3(emitter);
            emit_expression(emitter, expr->data.index_access.index);
            if (elem_size != 1U) {
                emit_load_immediate(emitter, 4, (int32_t_c89)elem_size);
                fprintf(emitter->output, "    mullw 3, 3, 4\n");
            }
            emit_pop_into(emitter, 4);
            fprintf(emitter->output, "    add 3, 4, 3\n");
            break;
        }

        case EXPR_FIELD_ACCESS: {
            SemanticType *base_type = expr->data.field_access.base->resolved_type;
            int32_t_c89 field_offset = expr->data.field_access.resolved_offset;

            if (base_type != NULL && base_type->kind == SEM_TYPE_POINTER) {
                emit_expression(emitter, expr->data.field_access.base);
            } else {
                emit_lvalue_address(emitter, expr->data.field_access.base);
            }
            if (field_offset != 0) {
                fprintf(emitter->output, "    addi 3, 3, %ld\n", (long)field_offset);
            }
            break;
        }

        default:
            diagnostic_report_error(emitter->diagnostics, expr->location,
                                    "expression is not addressable");
            emit_load_immediate(emitter, 3, 0);
            break;
    }
}

/* --------------------------------------------------------------------------
 * Aggregate initialization directly into destination address in frame
 * -------------------------------------------------------------------------- */

static void emit_initializer_into_addr(PowerPcEmitter *emitter,
                                       Expression *init_expr,
                                       int32_t_c89 local_frame_offset,
                                       SemanticType *target_type) {
    if (init_expr->kind == EXPR_UNDEFINED_LITERAL) {
        return;
    }

    if (init_expr->kind == EXPR_STRUCT_INITIALIZER &&
        target_type != NULL && target_type->kind == SEM_TYPE_STRUCT) {
        FieldInitializer *finit;
        for (finit = init_expr->data.struct_init.first_field; finit != NULL; finit = finit->next) {
            SemanticStructField *sfield;
            for (sfield = target_type->data.struct_type.first_field; sfield != NULL; sfield = sfield->next) {
                if (string_slice_equals(sfield->name, finit->field_name)) {
                    int32_t_c89 foff = local_frame_offset + (int32_t_c89)sfield->byte_offset;
                    if (sfield->field_type->kind == SEM_TYPE_STRUCT ||
                        sfield->field_type->kind == SEM_TYPE_ARRAY) {
                        emit_initializer_into_addr(emitter, finit->value, foff, sfield->field_type);
                    } else {
                        emit_expression_as_type(emitter, finit->value, sfield->field_type);
                        emit_store_to_addr_reg(emitter, 3, 31, foff, sfield->field_type);
                    }
                    break;
                }
            }
        }
        return;
    }

    if (init_expr->kind == EXPR_ARRAY_INITIALIZER &&
        target_type != NULL && target_type->kind == SEM_TYPE_ARRAY) {
        ExpressionListItem *item;
        uint32_t_c89 index = 0U;
        SemanticType *elem_type = target_type->data.array.element_type;

        for (item = init_expr->data.array_init.first_elem; item != NULL; item = item->next) {
            int32_t_c89 eoff = local_frame_offset + (int32_t_c89)(index * elem_type->size_bytes);
            if (elem_type->kind == SEM_TYPE_STRUCT || elem_type->kind == SEM_TYPE_ARRAY) {
                emit_initializer_into_addr(emitter, item->expression, eoff, elem_type);
            } else {
                emit_expression_as_type(emitter, item->expression, elem_type);
                emit_store_to_addr_reg(emitter, 3, 31, eoff, elem_type);
            }
            index += 1U;
        }
        return;
    }

    if (target_type != NULL &&
        (target_type->kind == SEM_TYPE_STRUCT || target_type->kind == SEM_TYPE_ARRAY)) {
        emit_lvalue_address(emitter, init_expr);
        fprintf(emitter->output, "    mr 4, 3\n");
        fprintf(emitter->output, "    addi 3, 31, %ld\n", (long)local_frame_offset);
        emit_copy_bytes(emitter, 3, 4, target_type->size_bytes);
        return;
    }

    emit_expression_as_type(emitter, init_expr, target_type);
    emit_store_to_addr_reg(emitter, 3, 31, local_frame_offset, target_type);
}

/* --------------------------------------------------------------------------
 * Coerced expression emission (handles ?T and !T wrapping)
 * -------------------------------------------------------------------------- */

static void emit_expression_as_type(PowerPcEmitter *emitter,
                                    Expression *expr,
                                    const SemanticType *target_type) {
    if (target_type != NULL && target_type->kind == SEM_TYPE_OPTIONAL) {
        if (expr->kind == EXPR_NULL_LITERAL) {
            emit_load_immediate(emitter, 3, 0);
            if (!target_type->data.optional_type.is_null_pointer_opt) {
                emit_load_immediate(emitter, 4, 0);
            }
            return;
        }
        if (expr->resolved_type != NULL && expr->resolved_type->kind == SEM_TYPE_OPTIONAL) {
            emit_expression(emitter, expr);
            return;
        }
        emit_expression(emitter, expr);
        if (!target_type->data.optional_type.is_null_pointer_opt) {
            emit_load_immediate(emitter, 4, 1);
        }
        return;
    }

    if (target_type != NULL && target_type->kind == SEM_TYPE_ERROR_UNION) {
        if (expr->resolved_type != NULL && expr->resolved_type->kind == SEM_TYPE_ERROR_SET) {
            emit_expression(emitter, expr);
            fprintf(emitter->output, "    mr 4, 3\n");
            emit_load_immediate(emitter, 3, 0);
            return;
        }
        if (expr->resolved_type != NULL && expr->resolved_type->kind == SEM_TYPE_ERROR_UNION) {
            emit_expression(emitter, expr);
            return;
        }
        if (target_type->data.error_union.payload_type != NULL &&
            target_type->data.error_union.payload_type->kind == SEM_TYPE_VOID) {
            emit_expression(emitter, expr);
            emit_load_immediate(emitter, 3, 0);
            emit_load_immediate(emitter, 4, 0);
            return;
        }
        emit_expression(emitter, expr);
        emit_load_immediate(emitter, 4, 0);
        return;
    }

    emit_expression(emitter, expr);
}

/* --------------------------------------------------------------------------
 * Expression emission (result value in r3, or r3:r4 for two-word types)
 * -------------------------------------------------------------------------- */

static void emit_builtin_call(PowerPcEmitter *emitter, Expression *expr) {
    StringSlice name = expr->data.builtin_call.builtin_name;
    ExpressionListItem *arg1 = expr->data.builtin_call.first_arg;
    ExpressionListItem *arg2 = (arg1 != NULL) ? arg1->next : NULL;

    if (string_slice_equals_cstr(name, "@sizeOf")) {
        uint32_t_c89 sz = (expr->data.builtin_call.type_arg != NULL &&
                           expr->data.builtin_call.type_arg->resolved_type != NULL)
                              ? expr->data.builtin_call.type_arg->resolved_type->size_bytes
                              : 0U;
        emit_load_immediate(emitter, 3, (int32_t_c89)sz);
        return;
    }

    if (string_slice_equals_cstr(name, "@alignOf")) {
        uint32_t_c89 al = (expr->data.builtin_call.type_arg != NULL &&
                           expr->data.builtin_call.type_arg->resolved_type != NULL)
                              ? expr->data.builtin_call.type_arg->resolved_type->align_bytes
                              : 1U;
        emit_load_immediate(emitter, 3, (int32_t_c89)al);
        return;
    }

    if (string_slice_equals_cstr(name, "@as") ||
        string_slice_equals_cstr(name, "@intCast") ||
        string_slice_equals_cstr(name, "@truncate") ||
        string_slice_equals_cstr(name, "@bitCast") ||
        string_slice_equals_cstr(name, "@ptrCast") ||
        string_slice_equals_cstr(name, "@intFromPtr") ||
        string_slice_equals_cstr(name, "@ptrFromInt") ||
        string_slice_equals_cstr(name, "@backingInt") ||
        string_slice_equals_cstr(name, "@fromBackingInt")) {
        if (arg1 != NULL) {
            emit_expression_as_type(emitter, arg1->expression, expr->resolved_type);
            if (expr->resolved_type != NULL && expr->resolved_type->kind == SEM_TYPE_INTEGER) {
                uint32_t_c89 bits = expr->resolved_type->data.integer.bit_width;
                bool_c89 is_signed = expr->resolved_type->data.integer.is_signed;
                if (bits == 8U) {
                    if (is_signed) {
                        fprintf(emitter->output, "    extsb 3, 3\n");
                    } else {
                        fprintf(emitter->output, "    andi. 3, 3, 255\n");
                    }
                } else if (bits == 16U) {
                    if (is_signed) {
                        fprintf(emitter->output, "    extsh 3, 3\n");
                    } else {
                        fprintf(emitter->output, "    andi. 3, 3, 65535\n");
                    }
                }
            }
        }
        return;
    }

    if (string_slice_equals_cstr(name, "@divTrunc") ||
        string_slice_equals_cstr(name, "@divExact") ||
        string_slice_equals_cstr(name, "@divFloor") ||
        string_slice_equals_cstr(name, "@divCeil") ||
        string_slice_equals_cstr(name, "@rem") ||
        string_slice_equals_cstr(name, "@mod")) {
        bool_c89 is_signed = type_is_signed_int(expr->resolved_type);
        if (arg1 == NULL || arg2 == NULL) {
            emit_load_immediate(emitter, 3, 0);
            return;
        }
        emit_expression(emitter, arg1->expression);
        emit_push_r3(emitter);
        emit_expression(emitter, arg2->expression);
        fprintf(emitter->output, "    mr 4, 3\n");
        emit_pop_into(emitter, 3);

        if (string_slice_equals_cstr(name, "@divTrunc") || string_slice_equals_cstr(name, "@divExact") ||
            string_slice_equals_cstr(name, "@divFloor")) {
            fprintf(emitter->output, "    %s 3, 3, 4\n", is_signed ? "divw" : "divwu");
        } else if (string_slice_equals_cstr(name, "@divCeil")) {
            if (!is_signed) {
                fprintf(emitter->output, "    add 5, 3, 4\n");
                fprintf(emitter->output, "    addi 5, 5, -1\n");
                fprintf(emitter->output, "    divwu 3, 5, 4\n");
            } else {
                uint32_t_c89 lbl_done = allocate_label(emitter);
                fprintf(emitter->output, "    divw 5, 3, 4\n");
                fprintf(emitter->output, "    mullw 6, 5, 4\n");
                fprintf(emitter->output, "    subf 6, 6, 3\n");
                fprintf(emitter->output, "    mr 3, 5\n");
                fprintf(emitter->output, "    cmpwi 0, 6, 0\n");
                fprintf(emitter->output, "    beq L_%lu\n", (unsigned long)lbl_done);
                fprintf(emitter->output, "    xor 7, 6, 4\n");
                fprintf(emitter->output, "    cmpwi 0, 7, 0\n");
                fprintf(emitter->output, "    blt L_%lu\n", (unsigned long)lbl_done);
                fprintf(emitter->output, "    addi 3, 3, 1\n");
                fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
            }
        } else {
            fprintf(emitter->output, "    %s 5, 3, 4\n", is_signed ? "divw" : "divwu");
            fprintf(emitter->output, "    mullw 5, 5, 4\n");
            fprintf(emitter->output, "    subf 3, 5, 3\n");
        }
        return;
    }

    emit_load_immediate(emitter, 3, 0);
}

static void emit_comparison(PowerPcEmitter *emitter,
                            BinaryOperator op,
                            bool_c89 is_signed) {
    const char *branch = "beq";
    uint32_t_c89 lbl_done = allocate_label(emitter);

    switch (op) {
        case BINARY_EQUAL:         branch = "beq"; break;
        case BINARY_NOT_EQUAL:     branch = "bne"; break;
        case BINARY_LESS:          branch = "blt"; break;
        case BINARY_LESS_EQUAL:    branch = "ble"; break;
        case BINARY_GREATER:       branch = "bgt"; break;
        case BINARY_GREATER_EQUAL: branch = "bge"; break;
        default:                   branch = "beq"; break;
    }

    fprintf(emitter->output, "    %s 0, 3, 4\n", is_signed ? "cmpw" : "cmplw");
    fprintf(emitter->output, "    li 3, 1\n");
    fprintf(emitter->output, "    %s L_%lu\n", branch, (unsigned long)lbl_done);
    fprintf(emitter->output, "    li 3, 0\n");
    fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
}

static void emit_switch(PowerPcEmitter *emitter, Expression *expr) {
    SwitchProng *prong;
    uint32_t_c89 prong_count = 0U;
    uint32_t_c89 *prong_labels;
    uint32_t_c89 lbl_end = allocate_label(emitter);
    uint32_t_c89 idx = 0U;
    int32_t_c89 subj_slot_offset;

    for (prong = expr->data.switch_expr.first_prong; prong != NULL; prong = prong->next) {
        prong_count += 1U;
    }
    prong_labels = (uint32_t_c89 *)memory_arena_allocate(emitter->arena,
                                                         (prong_count + 1U) * sizeof(uint32_t_c89));
    for (idx = 0U; idx < prong_count; idx += 1U) {
        prong_labels[idx] = allocate_label(emitter);
    }

    /* Evaluate switch subject and keep it in a temp slot */
    emit_expression(emitter, expr->data.switch_expr.subject);
    subj_slot_offset = emitter->temp_base_offset + emitter->temp_depth * 4;
    emit_push_r3(emitter);

    /* Dispatch table */
    idx = 0U;
    for (prong = expr->data.switch_expr.first_prong; prong != NULL; prong = prong->next, idx += 1U) {
        if (prong->is_else) {
            fprintf(emitter->output, "    b L_%lu\n", (unsigned long)prong_labels[idx]);
        } else {
            SwitchCaseItem *citem;
            for (citem = prong->first_case; citem != NULL; citem = citem->next) {
                if (citem->high_expr == NULL) {
                    emit_expression(emitter, citem->low_expr);
                    fprintf(emitter->output, "    mr 4, 3\n");
                    fprintf(emitter->output, "    lwz 3, %ld(31)\n", (long)subj_slot_offset);
                    fprintf(emitter->output, "    cmpw 0, 3, 4\n");
                    fprintf(emitter->output, "    beq L_%lu\n", (unsigned long)prong_labels[idx]);
                } else {
                    uint32_t_c89 lbl_next = allocate_label(emitter);
                    emit_expression(emitter, citem->low_expr);
                    fprintf(emitter->output, "    mr 4, 3\n");
                    fprintf(emitter->output, "    lwz 3, %ld(31)\n", (long)subj_slot_offset);
                    fprintf(emitter->output, "    cmpw 0, 3, 4\n");
                    fprintf(emitter->output, "    blt L_%lu\n", (unsigned long)lbl_next);
                    emit_expression(emitter, citem->high_expr);
                    fprintf(emitter->output, "    mr 4, 3\n");
                    fprintf(emitter->output, "    lwz 3, %ld(31)\n", (long)subj_slot_offset);
                    fprintf(emitter->output, "    cmpw 0, 3, 4\n");
                    fprintf(emitter->output, "    ble L_%lu\n", (unsigned long)prong_labels[idx]);
                    fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_next);
                }
            }
        }
    }
    fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_end);

    /* Emit prong bodies */
    idx = 0U;
    for (prong = expr->data.switch_expr.first_prong; prong != NULL; prong = prong->next, idx += 1U) {
        fprintf(emitter->output, "L_%lu:\n", (unsigned long)prong_labels[idx]);
        if (prong->result_stmt != NULL) {
            emit_statement(emitter, prong->result_stmt);
        } else if (prong->result_expr != NULL) {
            emit_expression_as_type(emitter, prong->result_expr, expr->resolved_type);
        }
        fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_end);
    }

    fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_end);
    emitter->temp_depth -= 1;
}

static void emit_slice_expression(PowerPcEmitter *emitter, Expression *expr) {
    SemanticType *base_type = expr->data.slice_expr.base->resolved_type;
    uint32_t_c89 elem_size = 1U;
    int32_t_c89 ptr_slot;
    int32_t_c89 len_slot;
    int32_t_c89 start_slot;

    if (expr->resolved_type != NULL && expr->resolved_type->kind == SEM_TYPE_SLICE) {
        elem_size = expr->resolved_type->data.slice.element_type->size_bytes;
    }

    /* Obtain base ptr in r3 and base len in r4 */
    if (base_type != NULL && base_type->kind == SEM_TYPE_ARRAY) {
        emit_lvalue_address(emitter, expr->data.slice_expr.base);
        emit_load_immediate(emitter, 4, (int32_t_c89)base_type->data.array.length);
    } else if (base_type != NULL && base_type->kind == SEM_TYPE_SLICE) {
        emit_expression(emitter, expr->data.slice_expr.base);
    } else {
        emit_expression(emitter, expr->data.slice_expr.base);
        emit_load_immediate(emitter, 4, 0);
    }

    ptr_slot = emitter->temp_base_offset + emitter->temp_depth * 4;
    emit_push_reg(emitter, 3);
    len_slot = emitter->temp_base_offset + emitter->temp_depth * 4;
    emit_push_reg(emitter, 4);

    if (expr->data.slice_expr.start_expr != NULL) {
        emit_expression(emitter, expr->data.slice_expr.start_expr);
    } else {
        emit_load_immediate(emitter, 3, 0);
    }
    start_slot = emitter->temp_base_offset + emitter->temp_depth * 4;
    emit_push_reg(emitter, 3);

    if (expr->data.slice_expr.end_expr != NULL) {
        emit_expression(emitter, expr->data.slice_expr.end_expr);
    } else {
        fprintf(emitter->output, "    lwz 3, %ld(31)\n", (long)len_slot);
    }

    /* r3 = end, load start into r5, compute len = end - start in r4 */
    fprintf(emitter->output, "    lwz 5, %ld(31)\n", (long)start_slot);
    fprintf(emitter->output, "    subf 4, 5, 3\n");

    /* Compute new ptr = base_ptr + start * elem_size in r3 */
    if (elem_size != 1U) {
        emit_load_immediate(emitter, 6, (int32_t_c89)elem_size);
        fprintf(emitter->output, "    mullw 5, 5, 6\n");
    }
    fprintf(emitter->output, "    lwz 3, %ld(31)\n", (long)ptr_slot);
    fprintf(emitter->output, "    add 3, 3, 5\n");

    emitter->temp_depth -= 3;
}

static void emit_call(PowerPcEmitter *emitter, Expression *expr) {
    SemanticType *fn_type = NULL;
    SemanticParamType *param = NULL;
    ExpressionListItem *arg;
    uint32_t_c89 total_words = 0U;
    uint32_t_c89 w;
    bool_c89 is_indirect = BOOL_FALSE;
    StringSlice direct_name;

    direct_name.data = NULL;
    direct_name.length = 0U;

    if (expr->data.call.resolved_method != NULL) {
        fn_type = expr->data.call.resolved_method->type;
        direct_name = expr->data.call.resolved_method->emitted_name;
    } else if (expr->data.call.callee->kind == EXPR_IDENTIFIER &&
               expr->data.call.callee->data.identifier.resolved_symbol != NULL &&
               expr->data.call.callee->data.identifier.resolved_symbol->kind == SYMBOL_FUNCTION) {
        SymbolEntry *fsym = expr->data.call.callee->data.identifier.resolved_symbol;
        fn_type = fsym->type;
        direct_name = fsym->emitted_name;
    } else {
        SemanticType *ct = expr->data.call.callee->resolved_type;
        is_indirect = BOOL_TRUE;
        if (ct != NULL && ct->kind == SEM_TYPE_POINTER &&
            ct->data.pointer.element_type->kind == SEM_TYPE_FUNCTION) {
            fn_type = ct->data.pointer.element_type;
        }
    }

    if (fn_type != NULL) {
        param = fn_type->data.function.first_param;
    }

    /* Push implicit self argument for struct method calls */
    if (expr->data.call.is_method_call) {
        if (expr->data.call.receiver_needs_address) {
            emit_lvalue_address(emitter, expr->data.call.method_receiver);
        } else {
            emit_expression(emitter, expr->data.call.method_receiver);
        }
        emit_push_reg(emitter, 3);
        total_words += 1U;
        if (param != NULL) {
            param = param->next;
        }
    }

    /* Evaluate explicit arguments left-to-right onto temp stack */
    for (arg = expr->data.call.first_arg; arg != NULL; arg = arg->next) {
        SemanticType *ptype = (param != NULL) ? param->param_type : arg->expression->resolved_type;
        emit_expression_as_type(emitter, arg->expression, ptype);
        emit_push_reg(emitter, 3);
        total_words += 1U;
        if (type_is_two_word(ptype)) {
            emit_push_reg(emitter, 4);
            total_words += 1U;
        }
        if (param != NULL) {
            param = param->next;
        }
    }

    if (total_words > 16U) {
        diagnostic_report_error(emitter->diagnostics, expr->location,
                                "more than 16 argument words not supported");
    }

    /* If indirect call, evaluate function pointer into r12 BEFORE loading arg regs */
    if (is_indirect) {
        emit_expression(emitter, expr->data.call.callee);
        fprintf(emitter->output, "    mr 12, 3\n");
    }

    /* Pop argument words in reverse order: words >= 8 go to stack 56(1)+, 0..7 go to r3..r10 */
    for (w = total_words; w > 0U; w -= 1U) {
        uint32_t_c89 idx = w - 1U;
        if (idx >= 8U) {
            int32_t_c89 stack_disp = AIX_CALLER_STACK_ARG_OFFSET + (int32_t_c89)((idx - 8U) * 4U);
            emit_pop_into(emitter, 0);
            fprintf(emitter->output, "    stw 0, %ld(1)\n", (long)stack_disp);
        } else {
            emit_pop_into(emitter, (int)(3U + idx));
        }
    }

    if (!is_indirect) {
        fprintf(emitter->output, "    bl .%.*s\n", (int)direct_name.length, direct_name.data);
        fprintf(emitter->output, "    nop\n");
    } else {
        /* AIX 32-bit XCOFF indirect call via function descriptor in r12 */
        fprintf(emitter->output, "    stw 2, 20(1)\n");
        fprintf(emitter->output, "    lwz 0, 0(12)\n");
        fprintf(emitter->output, "    lwz 2, 4(12)\n");
        fprintf(emitter->output, "    mtctr 0\n");
        fprintf(emitter->output, "    bctrl\n");
        fprintf(emitter->output, "    lwz 2, 20(1)\n");
    }
}

static void emit_expression(PowerPcEmitter *emitter, Expression *expr) {
    if (expr == NULL) {
        return;
    }

    switch (expr->kind) {
        case EXPR_INTEGER_LITERAL:
            emit_load_immediate(emitter, 3, (int32_t_c89)expr->data.integer_literal.value);
            break;

        case EXPR_CHARACTER_LITERAL:
            emit_load_immediate(emitter, 3, (int32_t_c89)expr->data.character_literal.value);
            break;

        case EXPR_BOOLEAN_LITERAL:
            emit_load_immediate(emitter, 3, expr->data.boolean_literal.value ? 1 : 0);
            break;

        case EXPR_UNDEFINED_LITERAL:
            emit_load_immediate(emitter, 3, 0);
            break;

        case EXPR_NULL_LITERAL:
            emit_load_immediate(emitter, 3, 0);
            emit_load_immediate(emitter, 4, 0);
            break;

        case EXPR_ERROR_VALUE:
            emit_load_immediate(emitter, 3, (int32_t_c89)expr->data.error_value.resolved_error_code);
            break;

        case EXPR_STRING_LITERAL: {
            uint32_t_c89 str_id = intern_string_literal(emitter,
                                                        expr->data.string_literal.bytes,
                                                        expr->data.string_literal.length);
            fprintf(emitter->output, "    lwz 3, T_str_%lu(2)\n", (unsigned long)str_id);
            break;
        }

        case EXPR_ENUM_LITERAL:
            emit_load_immediate(emitter, 3, expr->data.enum_literal.resolved_value);
            break;

        case EXPR_IDENTIFIER: {
            SymbolEntry *sym = expr->data.identifier.resolved_symbol;
            if (sym == NULL) {
                emit_load_immediate(emitter, 3, 0);
            } else if (sym->kind == SYMBOL_FUNCTION) {
                emit_symbol_address(emitter, sym, 3);
            } else if (sym->kind == SYMBOL_GLOBAL_VARIABLE && sym->has_const_int_value) {
                emit_load_immediate(emitter, 3, sym->const_int_value);
            } else if (sym->kind == SYMBOL_LOCAL_VARIABLE || sym->kind == SYMBOL_PARAMETER) {
                int32_t_c89 offset = AIX_LOCAL_BASE_OFFSET + sym->stack_offset;
                emit_load_from_addr_reg(emitter, 3, 31, offset, sym->type);
            } else if (sym->kind == SYMBOL_GLOBAL_VARIABLE) {
                emit_symbol_address(emitter, sym, 11);
                emit_load_from_addr_reg(emitter, 3, 11, 0, sym->type);
            } else {
                emit_load_immediate(emitter, 3, 0);
            }
            break;
        }

        case EXPR_UNARY: {
            if (expr->data.unary.op == UNARY_ADDRESS_OF) {
                emit_lvalue_address(emitter, expr->data.unary.operand);
            } else {
                emit_expression(emitter, expr->data.unary.operand);
                switch (expr->data.unary.op) {
                    case UNARY_NEGATE:
                    case UNARY_NEGATE_WRAP:
                        fprintf(emitter->output, "    neg 3, 3\n");
                        break;
                    case UNARY_BITWISE_NOT:
                        fprintf(emitter->output, "    nor 3, 3, 3\n");
                        break;
                    case UNARY_LOGICAL_NOT: {
                        uint32_t_c89 lbl_done = allocate_label(emitter);
                        fprintf(emitter->output, "    cmpwi 0, 3, 0\n");
                        fprintf(emitter->output, "    li 3, 1\n");
                        fprintf(emitter->output, "    beq L_%lu\n", (unsigned long)lbl_done);
                        fprintf(emitter->output, "    li 3, 0\n");
                        fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
                        break;
                    }
                    default:
                        break;
                }
            }
            break;
        }

        case EXPR_BINARY: {
            BinaryOperator op = expr->data.binary.op;

            if (op == BINARY_LOGICAL_AND) {
                uint32_t_c89 lbl_false = allocate_label(emitter);
                uint32_t_c89 lbl_done = allocate_label(emitter);
                emit_expression(emitter, expr->data.binary.left);
                fprintf(emitter->output, "    cmpwi 0, 3, 0\n");
                fprintf(emitter->output, "    beq L_%lu\n", (unsigned long)lbl_false);
                emit_expression(emitter, expr->data.binary.right);
                fprintf(emitter->output, "    cmpwi 0, 3, 0\n");
                fprintf(emitter->output, "    beq L_%lu\n", (unsigned long)lbl_false);
                fprintf(emitter->output, "    li 3, 1\n");
                fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_done);
                fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_false);
                fprintf(emitter->output, "    li 3, 0\n");
                fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
                break;
            }

            if (op == BINARY_LOGICAL_OR) {
                uint32_t_c89 lbl_true = allocate_label(emitter);
                uint32_t_c89 lbl_done = allocate_label(emitter);
                emit_expression(emitter, expr->data.binary.left);
                fprintf(emitter->output, "    cmpwi 0, 3, 0\n");
                fprintf(emitter->output, "    bne L_%lu\n", (unsigned long)lbl_true);
                emit_expression(emitter, expr->data.binary.right);
                fprintf(emitter->output, "    cmpwi 0, 3, 0\n");
                fprintf(emitter->output, "    bne L_%lu\n", (unsigned long)lbl_true);
                fprintf(emitter->output, "    li 3, 0\n");
                fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_done);
                fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_true);
                fprintf(emitter->output, "    li 3, 1\n");
                fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
                break;
            }

            /* Optional equality comparison with null: opt == null / opt != null */
            if ((op == BINARY_EQUAL || op == BINARY_NOT_EQUAL) &&
                expr->data.binary.left->resolved_type != NULL &&
                expr->data.binary.left->resolved_type->kind == SEM_TYPE_OPTIONAL &&
                expr->data.binary.right->kind == EXPR_NULL_LITERAL) {
                bool_c89 is_ptr_opt = expr->data.binary.left->resolved_type->data.optional_type.is_null_pointer_opt;
                emit_expression(emitter, expr->data.binary.left);
                if (!is_ptr_opt) {
                    fprintf(emitter->output, "    mr 3, 4\n");
                }
                emit_load_immediate(emitter, 4, 0);
                emit_comparison(emitter, op, BOOL_FALSE);
                break;
            }

            emit_expression(emitter, expr->data.binary.left);
            emit_push_r3(emitter);
            emit_expression(emitter, expr->data.binary.right);
            fprintf(emitter->output, "    mr 4, 3\n");
            emit_pop_into(emitter, 3);

            {
                bool_c89 is_signed = type_is_signed_int(expr->data.binary.left->resolved_type);
                switch (op) {
                    case BINARY_ADD:
                    case BINARY_ADD_WRAP:
                        fprintf(emitter->output, "    add 3, 3, 4\n");
                        break;
                    case BINARY_SUBTRACT:
                    case BINARY_SUBTRACT_WRAP:
                        fprintf(emitter->output, "    subf 3, 4, 3\n");
                        break;
                    case BINARY_MULTIPLY:
                    case BINARY_MULTIPLY_WRAP:
                        fprintf(emitter->output, "    mullw 3, 3, 4\n");
                        break;
                    case BINARY_DIVIDE:
                        fprintf(emitter->output, "    %s 3, 3, 4\n", is_signed ? "divw" : "divwu");
                        break;
                    case BINARY_REMAINDER:
                        fprintf(emitter->output, "    %s 5, 3, 4\n", is_signed ? "divw" : "divwu");
                        fprintf(emitter->output, "    mullw 5, 5, 4\n");
                        fprintf(emitter->output, "    subf 3, 5, 3\n");
                        break;
                    case BINARY_BITWISE_AND:
                        fprintf(emitter->output, "    and 3, 3, 4\n");
                        break;
                    case BINARY_BITWISE_OR:
                        fprintf(emitter->output, "    or 3, 3, 4\n");
                        break;
                    case BINARY_BITWISE_XOR:
                        fprintf(emitter->output, "    xor 3, 3, 4\n");
                        break;
                    case BINARY_SHIFT_LEFT:
                        fprintf(emitter->output, "    slw 3, 3, 4\n");
                        break;
                    case BINARY_SHIFT_RIGHT:
                        fprintf(emitter->output, "    %s 3, 3, 4\n", is_signed ? "sraw" : "srw");
                        break;
                    case BINARY_EQUAL:
                    case BINARY_NOT_EQUAL:
                    case BINARY_LESS:
                    case BINARY_LESS_EQUAL:
                    case BINARY_GREATER:
                    case BINARY_GREATER_EQUAL:
                        emit_comparison(emitter, op, is_signed);
                        break;
                    default:
                        break;
                }
            }
            break;
        }

        case EXPR_CALL:
            emit_call(emitter, expr);
            break;

        case EXPR_BUILTIN_CALL:
            emit_builtin_call(emitter, expr);
            break;

        case EXPR_INDEX:
            emit_lvalue_address(emitter, expr);
            emit_load_from_addr_reg(emitter, 3, 3, 0, expr->resolved_type);
            break;

        case EXPR_SLICE:
            emit_slice_expression(emitter, expr);
            break;

        case EXPR_DEREFERENCE:
            emit_expression(emitter, expr->data.dereference.operand);
            emit_load_from_addr_reg(emitter, 3, 3, 0, expr->resolved_type);
            break;

        case EXPR_UNWRAP_OPTIONAL:
            emit_expression(emitter, expr->data.unwrap_optional.operand);
            /* Payload is in r3 */
            break;

        case EXPR_ORELSE: {
            uint32_t_c89 lbl_done = allocate_label(emitter);
            SemanticType *lt = expr->data.orelse_expr.left->resolved_type;
            bool_c89 is_ptr_opt = (lt != NULL && lt->kind == SEM_TYPE_OPTIONAL &&
                                   lt->data.optional_type.is_null_pointer_opt);

            emit_expression(emitter, expr->data.orelse_expr.left);
            fprintf(emitter->output, "    cmpwi 0, %d, 0\n", is_ptr_opt ? 3 : 4);
            fprintf(emitter->output, "    bne L_%lu\n", (unsigned long)lbl_done);
            emit_expression(emitter, expr->data.orelse_expr.right);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
            break;
        }

        case EXPR_TRY: {
            uint32_t_c89 lbl_ok = allocate_label(emitter);

            emit_expression(emitter, expr->data.try_expr.operand);
            fprintf(emitter->output, "    cmpwi 0, 4, 0\n");
            fprintf(emitter->output, "    beq L_%lu\n", (unsigned long)lbl_ok);
            if (emitter->active_defers != NULL) {
                emit_push_reg(emitter, 4);
                emit_active_defers(emitter, NULL, BOOL_TRUE);
                emit_pop_into(emitter, 4);
            }
            emit_load_immediate(emitter, 3, 0);
            fprintf(emitter->output, "    b L_%lu\n", (unsigned long)emitter->epilogue_label);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_ok);
            break;
        }

        case EXPR_CATCH: {
            uint32_t_c89 lbl_done = allocate_label(emitter);

            emit_expression(emitter, expr->data.catch_expr.left);
            fprintf(emitter->output, "    cmpwi 0, 4, 0\n");
            fprintf(emitter->output, "    beq L_%lu\n", (unsigned long)lbl_done);
            if (expr->data.catch_expr.has_capture && expr->data.catch_expr.capture_symbol != NULL) {
                int32_t_c89 off = AIX_LOCAL_BASE_OFFSET + expr->data.catch_expr.capture_symbol->stack_offset;
                fprintf(emitter->output, "    stw 4, %ld(31)\n", (long)off);
            }
            if (expr->data.catch_expr.fallback_stmt != NULL) {
                emit_statement(emitter, expr->data.catch_expr.fallback_stmt);
            } else if (expr->data.catch_expr.fallback_expr != NULL) {
                emit_expression(emitter, expr->data.catch_expr.fallback_expr);
            }
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
            break;
        }

        case EXPR_FIELD_ACCESS: {
            if (expr->data.field_access.resolved_method != NULL) {
                emit_symbol_address(emitter, expr->data.field_access.resolved_method, 3);
                break;
            }
            if (expr->data.field_access.base->kind == EXPR_IDENTIFIER &&
                expr->data.field_access.base->data.identifier.resolved_symbol != NULL &&
                expr->data.field_access.base->data.identifier.resolved_symbol->kind == SYMBOL_TYPE &&
                expr->data.field_access.base->data.identifier.resolved_symbol->type->kind == SEM_TYPE_ENUM) {
                emit_load_immediate(emitter, 3, expr->data.field_access.resolved_offset);
                break;
            }
            if (expr->data.field_access.base->resolved_type != NULL &&
                expr->data.field_access.base->resolved_type->kind == SEM_TYPE_ARRAY &&
                string_slice_equals_cstr(expr->data.field_access.field_name, "len")) {
                emit_load_immediate(emitter, 3, expr->data.field_access.resolved_offset);
                break;
            }
            if (expr->data.field_access.base->resolved_type != NULL &&
                expr->data.field_access.base->resolved_type->kind == SEM_TYPE_SLICE) {
                emit_expression(emitter, expr->data.field_access.base);
                if (string_slice_equals_cstr(expr->data.field_access.field_name, "len")) {
                    fprintf(emitter->output, "    mr 3, 4\n");
                }
                break;
            }
            emit_lvalue_address(emitter, expr);
            emit_load_from_addr_reg(emitter, 3, 3, 0, expr->resolved_type);
            break;
        }

        case EXPR_IF: {
            uint32_t_c89 lbl_else = allocate_label(emitter);
            uint32_t_c89 lbl_end = allocate_label(emitter);

            emit_expression(emitter, expr->data.if_expr.condition);
            fprintf(emitter->output, "    cmpwi 0, 3, 0\n");
            fprintf(emitter->output, "    beq L_%lu\n", (unsigned long)lbl_else);
            emit_expression_as_type(emitter, expr->data.if_expr.then_expr, expr->resolved_type);
            fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_end);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_else);
            emit_expression_as_type(emitter, expr->data.if_expr.else_expr, expr->resolved_type);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_end);
            break;
        }

        case EXPR_SWITCH:
            emit_switch(emitter, expr);
            break;

        case EXPR_STRUCT_INITIALIZER:
        case EXPR_ARRAY_INITIALIZER:
            emit_load_immediate(emitter, 3, 0);
            break;
    }
}

/* --------------------------------------------------------------------------
 * Statement emission
 * -------------------------------------------------------------------------- */

static void emit_active_defers(PowerPcEmitter *emitter,
                               DeferEntry *stop_at,
                               bool_c89 include_errdefers) {
    DeferEntry *curr = emitter->active_defers;
    while (curr != stop_at && curr != NULL) {
        if (!curr->is_errdefer || include_errdefers) {
            emit_statement(emitter, curr->stmt);
        }
        curr = curr->next;
    }
}

static void emit_for_statement(PowerPcEmitter *emitter, Statement *stmt) {
    LoopLabels labels;
    uint32_t_c89 lbl_cond = allocate_label(emitter);
    uint32_t_c89 lbl_cont = allocate_label(emitter);
    uint32_t_c89 lbl_break = allocate_label(emitter);
    int32_t_c89 counter_off = AIX_LOCAL_BASE_OFFSET + stmt->data.for_stmt.loop_counter_offset;
    int32_t_c89 limit_off = AIX_LOCAL_BASE_OFFSET + stmt->data.for_stmt.loop_limit_offset;
    int32_t_c89 ptr_off = AIX_LOCAL_BASE_OFFSET + stmt->data.for_stmt.loop_ptr_offset;
    uint32_t_c89 elem_size = 4U;

    labels.continue_label = lbl_cont;
    labels.break_label = lbl_break;
    labels.parent = emitter->current_loop;
    emitter->current_loop = &labels;

    if (stmt->data.for_stmt.is_range) {
        emit_expression(emitter, stmt->data.for_stmt.iterable);
        fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)counter_off);
        emit_expression(emitter, stmt->data.for_stmt.range_end);
        fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)limit_off);
    } else {
        SemanticType *iter_type = stmt->data.for_stmt.iterable->resolved_type;
        if (iter_type != NULL && iter_type->kind == SEM_TYPE_ARRAY) {
            elem_size = iter_type->data.array.element_type->size_bytes;
            emit_lvalue_address(emitter, stmt->data.for_stmt.iterable);
            fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)ptr_off);
            emit_load_immediate(emitter, 3, (int32_t_c89)iter_type->data.array.length);
            fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)limit_off);
        } else if (iter_type != NULL && iter_type->kind == SEM_TYPE_SLICE) {
            elem_size = iter_type->data.slice.element_type->size_bytes;
            emit_expression(emitter, stmt->data.for_stmt.iterable);
            fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)ptr_off);
            fprintf(emitter->output, "    stw 4, %ld(31)\n", (long)limit_off);
        }
        emit_load_immediate(emitter, 3, 0);
        fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)counter_off);
    }

    fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_cond);
    fprintf(emitter->output, "    lwz 3, %ld(31)\n", (long)counter_off);
    fprintf(emitter->output, "    lwz 4, %ld(31)\n", (long)limit_off);
    fprintf(emitter->output, "    cmplw 0, 3, 4\n");
    fprintf(emitter->output, "    bge L_%lu\n", (unsigned long)lbl_break);

    /* Bind loop captures */
    if (stmt->data.for_stmt.is_range) {
        if (stmt->data.for_stmt.elem_symbol != NULL) {
            int32_t_c89 eoff = AIX_LOCAL_BASE_OFFSET + stmt->data.for_stmt.elem_symbol->stack_offset;
            fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)eoff);
        }
    } else {
        if (stmt->data.for_stmt.elem_symbol != NULL) {
            int32_t_c89 eoff = AIX_LOCAL_BASE_OFFSET + stmt->data.for_stmt.elem_symbol->stack_offset;
            fprintf(emitter->output, "    lwz 3, %ld(31)\n", (long)counter_off);
            if (elem_size != 1U) {
                emit_load_immediate(emitter, 4, (int32_t_c89)elem_size);
                fprintf(emitter->output, "    mullw 3, 3, 4\n");
            }
            fprintf(emitter->output, "    lwz 4, %ld(31)\n", (long)ptr_off);
            fprintf(emitter->output, "    add 3, 4, 3\n");
            if (stmt->data.for_stmt.elem_is_ptr) {
                fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)eoff);
            } else {
                emit_load_from_addr_reg(emitter, 3, 3, 0, stmt->data.for_stmt.elem_symbol->type);
                emit_store_to_addr_reg(emitter, 3, 31, eoff, stmt->data.for_stmt.elem_symbol->type);
            }
        }
        if (stmt->data.for_stmt.index_symbol != NULL) {
            int32_t_c89 ioff = AIX_LOCAL_BASE_OFFSET + stmt->data.for_stmt.index_symbol->stack_offset;
            if (stmt->data.for_stmt.has_index_range && stmt->data.for_stmt.index_start != NULL) {
                emit_expression(emitter, stmt->data.for_stmt.index_start);
                fprintf(emitter->output, "    lwz 4, %ld(31)\n", (long)counter_off);
                fprintf(emitter->output, "    add 3, 3, 4\n");
            } else {
                fprintf(emitter->output, "    lwz 3, %ld(31)\n", (long)counter_off);
            }
            fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)ioff);
        }
    }

    emit_statement(emitter, stmt->data.for_stmt.body);

    fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_cont);
    fprintf(emitter->output, "    lwz 3, %ld(31)\n", (long)counter_off);
    fprintf(emitter->output, "    addi 3, 3, 1\n");
    fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)counter_off);
    fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_cond);
    fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_break);

    emitter->current_loop = labels.parent;
}

static void emit_statement(PowerPcEmitter *emitter, Statement *stmt) {
    if (stmt == NULL) {
        return;
    }

    switch (stmt->kind) {
        case STMT_BLOCK: {
            DeferEntry *saved_defers = emitter->active_defers;
            Statement *curr;

            for (curr = stmt->data.block.first_stmt; curr != NULL; curr = curr->next) {
                emit_statement(emitter, curr);
            }
            emit_active_defers(emitter, saved_defers, BOOL_FALSE);
            emitter->active_defers = saved_defers;
            break;
        }

        case STMT_VARIABLE_DECL: {
            SymbolEntry *sym = stmt->data.var_decl.resolved_symbol;
            int32_t_c89 offset = AIX_LOCAL_BASE_OFFSET + sym->stack_offset;
            emit_initializer_into_addr(emitter, stmt->data.var_decl.initializer, offset, sym->type);
            break;
        }

        case STMT_ASSIGNMENT: {
            AssignmentOperator op = stmt->data.assignment.op;
            SemanticType *target_type = stmt->data.assignment.target->resolved_type;

            if (op == ASSIGN_SIMPLE &&
                stmt->data.assignment.target->kind == EXPR_IDENTIFIER &&
                string_slice_equals_cstr(stmt->data.assignment.target->data.identifier.name, "_")) {
                emit_expression(emitter, stmt->data.assignment.value);
                break;
            }

            if (op == ASSIGN_SIMPLE &&
                target_type != NULL &&
                (target_type->kind == SEM_TYPE_STRUCT || target_type->kind == SEM_TYPE_ARRAY)) {
                emit_lvalue_address(emitter, stmt->data.assignment.target);
                emit_push_r3(emitter);
                emit_lvalue_address(emitter, stmt->data.assignment.value);
                fprintf(emitter->output, "    mr 4, 3\n");
                emit_pop_into(emitter, 3);
                emit_copy_bytes(emitter, 3, 4, target_type->size_bytes);
                break;
            }

            emit_lvalue_address(emitter, stmt->data.assignment.target);
            emit_push_r3(emitter);

            if (op == ASSIGN_SIMPLE) {
                emit_expression_as_type(emitter, stmt->data.assignment.value, target_type);
                emit_pop_into(emitter, 5);
                emit_store_to_addr_reg(emitter, 3, 5, 0, target_type);
            } else {
                bool_c89 is_signed = type_is_signed_int(target_type);
                emit_expression(emitter, stmt->data.assignment.value);
                fprintf(emitter->output, "    mr 4, 3\n");
                emit_pop_into(emitter, 5);
                emit_load_from_addr_reg(emitter, 3, 5, 0, target_type);
                switch (op) {
                    case ASSIGN_ADD:
                    case ASSIGN_ADD_WRAP:      fprintf(emitter->output, "    add 3, 3, 4\n"); break;
                    case ASSIGN_SUBTRACT:
                    case ASSIGN_SUBTRACT_WRAP: fprintf(emitter->output, "    subf 3, 4, 3\n"); break;
                    case ASSIGN_MULTIPLY:
                    case ASSIGN_MULTIPLY_WRAP: fprintf(emitter->output, "    mullw 3, 3, 4\n"); break;
                    case ASSIGN_DIVIDE:        fprintf(emitter->output, "    %s 3, 3, 4\n", is_signed ? "divw" : "divwu"); break;
                    case ASSIGN_REMAINDER:
                        fprintf(emitter->output, "    %s 6, 3, 4\n", is_signed ? "divw" : "divwu");
                        fprintf(emitter->output, "    mullw 6, 6, 4\n");
                        fprintf(emitter->output, "    subf 3, 6, 3\n");
                        break;
                    case ASSIGN_BITWISE_AND:   fprintf(emitter->output, "    and 3, 3, 4\n"); break;
                    case ASSIGN_BITWISE_OR:    fprintf(emitter->output, "    or 3, 3, 4\n"); break;
                    case ASSIGN_BITWISE_XOR:   fprintf(emitter->output, "    xor 3, 3, 4\n"); break;
                    case ASSIGN_SHIFT_LEFT:    fprintf(emitter->output, "    slw 3, 3, 4\n"); break;
                    case ASSIGN_SHIFT_RIGHT:   fprintf(emitter->output, "    %s 3, 3, 4\n", is_signed ? "sraw" : "srw"); break;
                    default: break;
                }
                emit_store_to_addr_reg(emitter, 3, 5, 0, target_type);
            }
            break;
        }

        case STMT_EXPRESSION:
            emit_expression(emitter, stmt->data.expr_stmt.expression);
            break;

        case STMT_IF: {
            uint32_t_c89 lbl_else = allocate_label(emitter);
            uint32_t_c89 lbl_end = allocate_label(emitter);
            SemanticType *ct = stmt->data.if_stmt.condition->resolved_type;
            bool_c89 is_non_ptr_opt = (stmt->data.if_stmt.has_capture && ct != NULL &&
                                       ct->kind == SEM_TYPE_OPTIONAL &&
                                       !ct->data.optional_type.is_null_pointer_opt);

            emit_expression(emitter, stmt->data.if_stmt.condition);
            fprintf(emitter->output, "    cmpwi 0, %d, 0\n", is_non_ptr_opt ? 4 : 3);
            if (stmt->data.if_stmt.else_branch != NULL) {
                fprintf(emitter->output, "    beq L_%lu\n", (unsigned long)lbl_else);
                if (stmt->data.if_stmt.has_capture && stmt->data.if_stmt.capture_symbol != NULL) {
                    int32_t_c89 coff = AIX_LOCAL_BASE_OFFSET + stmt->data.if_stmt.capture_symbol->stack_offset;
                    emit_store_to_addr_reg(emitter, 3, 31, coff, stmt->data.if_stmt.capture_symbol->type);
                }
                emit_statement(emitter, stmt->data.if_stmt.then_branch);
                fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_end);
                fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_else);
                emit_statement(emitter, stmt->data.if_stmt.else_branch);
                fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_end);
            } else {
                fprintf(emitter->output, "    beq L_%lu\n", (unsigned long)lbl_end);
                if (stmt->data.if_stmt.has_capture && stmt->data.if_stmt.capture_symbol != NULL) {
                    int32_t_c89 coff = AIX_LOCAL_BASE_OFFSET + stmt->data.if_stmt.capture_symbol->stack_offset;
                    emit_store_to_addr_reg(emitter, 3, 31, coff, stmt->data.if_stmt.capture_symbol->type);
                }
                emit_statement(emitter, stmt->data.if_stmt.then_branch);
                fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_end);
            }
            break;
        }

        case STMT_WHILE: {
            LoopLabels labels;
            uint32_t_c89 lbl_cond = allocate_label(emitter);
            uint32_t_c89 lbl_cont = allocate_label(emitter);
            uint32_t_c89 lbl_break = allocate_label(emitter);
            SemanticType *ct = stmt->data.while_stmt.condition->resolved_type;
            bool_c89 is_non_ptr_opt = (stmt->data.while_stmt.has_capture && ct != NULL &&
                                       ct->kind == SEM_TYPE_OPTIONAL &&
                                       !ct->data.optional_type.is_null_pointer_opt);

            labels.continue_label = lbl_cont;
            labels.break_label = lbl_break;
            labels.parent = emitter->current_loop;
            emitter->current_loop = &labels;

            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_cond);
            emit_expression(emitter, stmt->data.while_stmt.condition);
            fprintf(emitter->output, "    cmpwi 0, %d, 0\n", is_non_ptr_opt ? 4 : 3);
            fprintf(emitter->output, "    beq L_%lu\n", (unsigned long)lbl_break);

            if (stmt->data.while_stmt.has_capture && stmt->data.while_stmt.capture_symbol != NULL) {
                int32_t_c89 coff = AIX_LOCAL_BASE_OFFSET + stmt->data.while_stmt.capture_symbol->stack_offset;
                emit_store_to_addr_reg(emitter, 3, 31, coff, stmt->data.while_stmt.capture_symbol->type);
            }

            emit_statement(emitter, stmt->data.while_stmt.body);

            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_cont);
            if (stmt->data.while_stmt.continue_stmt != NULL) {
                emit_statement(emitter, stmt->data.while_stmt.continue_stmt);
            }
            fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_cond);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_break);

            emitter->current_loop = labels.parent;
            break;
        }

        case STMT_FOR:
            emit_for_statement(emitter, stmt);
            break;

        case STMT_RETURN: {
            bool_c89 returning_error = BOOL_FALSE;
            if (stmt->data.return_stmt.value != NULL) {
                if (stmt->data.return_stmt.value->resolved_type != NULL &&
                    stmt->data.return_stmt.value->resolved_type->kind == SEM_TYPE_ERROR_SET) {
                    returning_error = BOOL_TRUE;
                }
                emit_expression_as_type(emitter, stmt->data.return_stmt.value, emitter->current_return_type);
                if (emitter->active_defers != NULL) {
                    emit_push_reg(emitter, 3);
                    if (type_is_two_word(emitter->current_return_type)) {
                        emit_push_reg(emitter, 4);
                    }
                    emit_active_defers(emitter, NULL, returning_error);
                    if (type_is_two_word(emitter->current_return_type)) {
                        emit_pop_into(emitter, 4);
                    }
                    emit_pop_into(emitter, 3);
                }
            } else {
                emit_active_defers(emitter, NULL, BOOL_FALSE);
                if (emitter->current_return_type != NULL &&
                    emitter->current_return_type->kind == SEM_TYPE_ERROR_UNION) {
                    emit_load_immediate(emitter, 3, 0);
                    emit_load_immediate(emitter, 4, 0);
                }
            }
            fprintf(emitter->output, "    b L_%lu\n", (unsigned long)emitter->epilogue_label);
            break;
        }

        case STMT_BREAK:
            if (emitter->current_loop != NULL) {
                fprintf(emitter->output, "    b L_%lu\n",
                        (unsigned long)emitter->current_loop->break_label);
            }
            break;

        case STMT_CONTINUE:
            if (emitter->current_loop != NULL) {
                fprintf(emitter->output, "    b L_%lu\n",
                        (unsigned long)emitter->current_loop->continue_label);
            }
            break;

        case STMT_DEFER:
        case STMT_ERRDEFER: {
            DeferEntry *entry;
            entry = (DeferEntry *)memory_arena_allocate_zeroed(emitter->arena, sizeof(DeferEntry));
            entry->stmt = stmt->data.defer_stmt.deferred_stmt;
            entry->is_errdefer = (stmt->kind == STMT_ERRDEFER) ? BOOL_TRUE : BOOL_FALSE;
            entry->next = emitter->active_defers;
            emitter->active_defers = entry;
            break;
        }
    }
}

/* --------------------------------------------------------------------------
 * Function and translation unit emission
 * -------------------------------------------------------------------------- */

static void emit_function(PowerPcEmitter *emitter, Declaration *decl) {
    ParameterDecl *param;
    int32_t_c89 total_frame;
    bool_c89 export_symbol;
    StringSlice ename = decl->emitted_name;

    if (decl->data.function.body == NULL) {
        return;
    }

    export_symbol = (decl->linkage == LINKAGE_EXPORT) ||
                    (decl->is_public && string_slice_equals_cstr(ename, "main"));

    total_frame = AIX_LOCAL_BASE_OFFSET +
                  decl->data.function.local_frame_bytes +
                  TEMP_STACK_BYTES + 16;
    total_frame = (total_frame + 15) & ~15;

    emitter->current_return_type = decl->resolved_symbol->type->data.function.return_type;
    emitter->frame_size = total_frame;
    emitter->temp_base_offset = AIX_LOCAL_BASE_OFFSET + decl->data.function.local_frame_bytes;
    emitter->temp_depth = 0;
    emitter->epilogue_label = allocate_label(emitter);
    emitter->current_loop = NULL;
    emitter->active_defers = NULL;

    if (export_symbol) {
        fprintf(emitter->output, "    .globl %.*s\n", (int)ename.length, ename.data);
        fprintf(emitter->output, "    .globl .%.*s\n", (int)ename.length, ename.data);
    }
    fprintf(emitter->output, "    .csect %.*s[DS]\n", (int)ename.length, ename.data);
    fprintf(emitter->output, "%.*s:\n", (int)ename.length, ename.data);
    fprintf(emitter->output, "    .long .%.*s, TOC[tc0], 0\n\n",
            (int)ename.length, ename.data);

    fprintf(emitter->output, "    .csect .text[PR]\n");
    fprintf(emitter->output, "    .align 2\n");
    fprintf(emitter->output, ".%.*s:\n", (int)ename.length, ename.data);

    /* AIX 32-bit PowerPC prologue */
    fprintf(emitter->output, "    mflr 0\n");
    fprintf(emitter->output, "    stw 0, 8(1)\n");
    fprintf(emitter->output, "    stw 31, -4(1)\n");
    fprintf(emitter->output, "    stwu 1, %ld(1)\n", (long)(-total_frame));
    fprintf(emitter->output, "    mr 31, 1\n");

    /* Spill incoming parameters (words 0..7 from r3..r10, words >= 8 from caller's stack) */
    for (param = decl->data.function.first_param; param != NULL; param = param->next) {
        SymbolEntry *psym = param->resolved_symbol;
        if (psym == NULL) {
            continue;
        }
        {
            int32_t_c89 dst_off = AIX_LOCAL_BASE_OFFSET + psym->stack_offset;
            uint32_t_c89 idx = psym->param_index;
            if (type_is_two_word(psym->type)) {
                if (idx < 8U) {
                    fprintf(emitter->output, "    stw %u, %ld(31)\n", (unsigned int)(3U + idx), (long)dst_off);
                } else {
                    int32_t_c89 src_off = total_frame + AIX_CALLER_STACK_ARG_OFFSET + (int32_t_c89)((idx - 8U) * 4U);
                    fprintf(emitter->output, "    lwz 0, %ld(31)\n", (long)src_off);
                    fprintf(emitter->output, "    stw 0, %ld(31)\n", (long)dst_off);
                }
                if (idx + 1U < 8U) {
                    fprintf(emitter->output, "    stw %u, %ld(31)\n", (unsigned int)(4U + idx), (long)(dst_off + 4));
                } else {
                    int32_t_c89 src_off = total_frame + AIX_CALLER_STACK_ARG_OFFSET + (int32_t_c89)((idx + 1U - 8U) * 4U);
                    fprintf(emitter->output, "    lwz 0, %ld(31)\n", (long)src_off);
                    fprintf(emitter->output, "    stw 0, %ld(31)\n", (long)(dst_off + 4));
                }
            } else {
                if (idx < 8U) {
                    emit_store_to_addr_reg(emitter, (int)(3U + idx), 31, dst_off, psym->type);
                } else {
                    int32_t_c89 src_off = total_frame + AIX_CALLER_STACK_ARG_OFFSET + (int32_t_c89)((idx - 8U) * 4U);
                    fprintf(emitter->output, "    lwz 0, %ld(31)\n", (long)src_off);
                    emit_store_to_addr_reg(emitter, 0, 31, dst_off, psym->type);
                }
            }
        }
    }

    emit_statement(emitter, decl->data.function.body);

    /* Ensure void or !void main returns exit status 0 to AIX crt0 */
    if (string_slice_equals_cstr(ename, "main") &&
        decl->data.function.return_type != NULL &&
        decl->data.function.return_type->resolved_type != NULL) {
        SemanticType *rt = decl->data.function.return_type->resolved_type;
        if (rt->kind == SEM_TYPE_VOID) {
            fprintf(emitter->output, "    li 3, 0\n");
        } else if (rt->kind == SEM_TYPE_ERROR_UNION &&
                   rt->data.error_union.payload_type->kind == SEM_TYPE_VOID) {
            fprintf(emitter->output, "    li 3, 0\n");
            fprintf(emitter->output, "    li 4, 0\n");
        }
    }

    fprintf(emitter->output, "L_%lu:\n", (unsigned long)emitter->epilogue_label);
    fprintf(emitter->output, "    addi 1, 1, %ld\n", (long)total_frame);
    fprintf(emitter->output, "    lwz 0, 8(1)\n");
    fprintf(emitter->output, "    lwz 31, -4(1)\n");
    fprintf(emitter->output, "    mtlr 0\n");
    fprintf(emitter->output, "    blr\n\n");
}

void powerpc_emitter_initialize(PowerPcEmitter *emitter,
                                FILE *output,
                                MemoryArena *arena,
                                DiagnosticContext *diagnostics) {
    memset(emitter, 0, sizeof(PowerPcEmitter));
    emitter->output = output;
    emitter->arena = arena;
    emitter->diagnostics = diagnostics;
}

void powerpc_emitter_emit_unit(PowerPcEmitter *emitter,
                               TranslationUnit *unit) {
    Declaration *decl;
    StringPoolEntry *str_entry;
    FunctionTocEntry *fn_toc;

    fprintf(emitter->output, "    .file \"%s\"\n",
            unit->file_path != NULL ? unit->file_path : "input.zig");
    fprintf(emitter->output, "    .machine \"ppc\"\n\n");

    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_FUNCTION && decl->linkage == LINKAGE_EXTERN) {
            fprintf(emitter->output, "    .extern .%.*s\n",
                    (int)decl->emitted_name.length, decl->emitted_name.data);
        }
    }
    fprintf(emitter->output, "\n");

    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_FUNCTION && decl->data.function.body != NULL) {
            emit_function(emitter, decl);
        }
    }

    /* Emit global variables in .data[RW] */
    fprintf(emitter->output, "    .csect .data[RW]\n");
    fprintf(emitter->output, "    .align 2\n");
    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_VARIABLE && decl->resolved_symbol != NULL &&
            !decl->resolved_symbol->has_const_int_value) {
            uint32_t_c89 sz = decl->resolved_symbol->type->size_bytes;
            int32_t_c89 init_val = 0;

            if (decl->data.variable.initializer != NULL &&
                decl->data.variable.initializer->kind == EXPR_INTEGER_LITERAL) {
                init_val = (int32_t_c89)decl->data.variable.initializer->data.integer_literal.value;
            }
            if (decl->linkage == LINKAGE_EXPORT) {
                fprintf(emitter->output, "    .globl %.*s\n",
                        (int)decl->name.length, decl->name.data);
                fprintf(emitter->output, "%.*s:\n",
                        (int)decl->name.length, decl->name.data);
            } else {
                fprintf(emitter->output, "g_%.*s:\n",
                        (int)decl->name.length, decl->name.data);
            }
            if (sz == 1U) {
                fprintf(emitter->output, "    .byte %ld\n", (long)(init_val & 0xFF));
                fprintf(emitter->output, "    .align 2\n");
            } else if (sz == 2U) {
                fprintf(emitter->output, "    .short %ld\n", (long)(init_val & 0xFFFF));
                fprintf(emitter->output, "    .align 2\n");
            } else if (sz == 4U) {
                fprintf(emitter->output, "    .long %ld\n", (long)init_val);
            } else {
                fprintf(emitter->output, "    .space %lu\n", (unsigned long)sz);
                fprintf(emitter->output, "    .align 2\n");
            }
        }
    }
    fprintf(emitter->output, "\n");

    if (emitter->first_string != NULL) {
        fprintf(emitter->output, "    .csect .rodata[RO]\n");
        fprintf(emitter->output, "    .align 2\n");
        for (str_entry = emitter->first_string; str_entry != NULL; str_entry = str_entry->next) {
            size_t i;
            fprintf(emitter->output, "L_str_%lu:\n", (unsigned long)str_entry->id);
            for (i = 0; i < str_entry->length; i += 1U) {
                fprintf(emitter->output, "    .byte %u\n",
                        (unsigned int)(unsigned char)str_entry->bytes[i]);
            }
            fprintf(emitter->output, "    .byte 0\n");
            fprintf(emitter->output, "    .align 2\n");
        }
        fprintf(emitter->output, "\n");
    }

    /* Emit TOC entries for strings, globals, and function descriptors */
    fprintf(emitter->output, "    .toc\n");
    for (str_entry = emitter->first_string; str_entry != NULL; str_entry = str_entry->next) {
        fprintf(emitter->output, "T_str_%lu:\n", (unsigned long)str_entry->id);
        fprintf(emitter->output, "    .tc L_str_%lu[TC], L_str_%lu\n",
                (unsigned long)str_entry->id, (unsigned long)str_entry->id);
    }
    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_VARIABLE && decl->resolved_symbol != NULL &&
            !decl->resolved_symbol->has_const_int_value) {
            fprintf(emitter->output, "T_g_%.*s:\n", (int)decl->name.length, decl->name.data);
            if (decl->linkage == LINKAGE_EXPORT) {
                fprintf(emitter->output, "    .tc %.*s[TC], %.*s\n",
                        (int)decl->name.length, decl->name.data,
                        (int)decl->name.length, decl->name.data);
            } else {
                fprintf(emitter->output, "    .tc g_%.*s[TC], g_%.*s\n",
                        (int)decl->name.length, decl->name.data,
                        (int)decl->name.length, decl->name.data);
            }
        }
    }
    for (fn_toc = emitter->first_fn_toc; fn_toc != NULL; fn_toc = fn_toc->next) {
        fprintf(emitter->output, "T_fn_%.*s:\n",
                (int)fn_toc->emitted_name.length, fn_toc->emitted_name.data);
        fprintf(emitter->output, "    .tc %.*s[TC], %.*s\n",
                (int)fn_toc->emitted_name.length, fn_toc->emitted_name.data,
                (int)fn_toc->emitted_name.length, fn_toc->emitted_name.data);
    }
}
