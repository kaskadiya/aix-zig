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
#define AIX_LOCAL_BASE_OFFSET       96
#define TEMP_STACK_SLOT_COUNT       128
#define TEMP_STACK_BYTES            (TEMP_STACK_SLOT_COUNT * 4)

/* --------------------------------------------------------------------------
 * Forward declarations
 * -------------------------------------------------------------------------- */

static void emit_expression(PowerPcEmitter *emitter, Expression *expr);
static void emit_expression_as_type(PowerPcEmitter *emitter,
                                    Expression *expr,
                                    const SemanticType *target_type);
static void emit_lvalue_address(PowerPcEmitter *emitter, Expression *expr);
static void emit_initializer_into_addr(PowerPcEmitter *emitter,
                                       Expression *init_expr,
                                       int32_t_c89 local_frame_offset,
                                       SemanticType *target_type);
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

static uint32_t_c89 intern_float_literal(PowerPcEmitter *emitter,
                                         double value,
                                         bool_c89 is_f32) {
    FloatPoolEntry *entry;

    entry = (FloatPoolEntry *)memory_arena_allocate_zeroed(emitter->arena,
                                                           sizeof(FloatPoolEntry));
    entry->id = emitter->next_float_id;
    emitter->next_float_id += 1U;
    entry->value = value;
    entry->is_f32 = is_f32;

    if (emitter->first_float == NULL) {
        emitter->first_float = entry;
    } else {
        emitter->last_float->next = entry;
    }
    emitter->last_float = entry;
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

static bool_c89 type_is_64_int(const SemanticType *type) {
    return type != NULL && type->kind == SEM_TYPE_INTEGER && type->data.integer.bit_width == 64U;
}

static bool_c89 type_is_float(const SemanticType *type) {
    return type != NULL && (type->kind == SEM_TYPE_FLOAT || type->kind == SEM_TYPE_COMPTIME_FLOAT);
}

static bool_c89 type_is_f16(const SemanticType *type) {
    return type != NULL && type->kind == SEM_TYPE_FLOAT && type->data.float_type.bit_width == 16U;
}

static bool_c89 type_is_f32(const SemanticType *type) {
    return type != NULL && type->kind == SEM_TYPE_FLOAT && type->data.float_type.bit_width == 32U;
}

static bool_c89 type_is_f80(const SemanticType *type) {
    return type != NULL && type->kind == SEM_TYPE_FLOAT && type->data.float_type.bit_width == 80U;
}

static bool_c89 type_is_f128(const SemanticType *type) {
    return type != NULL && type->kind == SEM_TYPE_FLOAT && type->data.float_type.bit_width == 128U;
}

static bool_c89 type_is_two_word(const SemanticType *type) {
    if (type == NULL) {
        return BOOL_FALSE;
    }
    if (type->kind == SEM_TYPE_SLICE) {
        return BOOL_TRUE;
    }
    if (type->kind == SEM_TYPE_ERROR_UNION && type->size_bytes == 8U) {
        return BOOL_TRUE;
    }
    if (type_is_64_int(type)) {
        return BOOL_TRUE;
    }
    if (type->kind == SEM_TYPE_OPTIONAL && !type->data.optional_type.is_null_pointer_opt &&
        type->size_bytes == 8U) {
        return BOOL_TRUE;
    }
    return BOOL_FALSE;
}

static bool_c89 type_is_three_word(const SemanticType *type) {
    return type != NULL &&
           (type->kind == SEM_TYPE_ERROR_UNION || type->kind == SEM_TYPE_OPTIONAL) &&
           type->size_bytes == 12U;
}

static bool_c89 type_is_128_int(const SemanticType *type) {
    return type != NULL && type->kind == SEM_TYPE_INTEGER && type->data.integer.bit_width > 64U;
}

static bool_c89 type_is_multiword_aggregate(const SemanticType *type) {
    return type != NULL &&
           (type->kind == SEM_TYPE_STRUCT ||
            type->kind == SEM_TYPE_UNION ||
            type->kind == SEM_TYPE_ARRAY) &&
           type->size_bytes > 4U;
}

static bool_c89 type_uses_sret(const SemanticType *type) {
    return type != NULL && (type->kind == SEM_TYPE_STRUCT ||
                            type->kind == SEM_TYPE_UNION ||
                            type->kind == SEM_TYPE_ARRAY ||
                            type->kind == SEM_TYPE_VECTOR ||
                            type_is_128_int(type));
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

static void emit_fp_addr(PowerPcEmitter *emitter, int dest_reg, int32_t_c89 offset) {
    if (offset >= -32768 && offset <= 32767) {
        fprintf(emitter->output, "    addi %d, 31, %ld\n", dest_reg, (long)offset);
    } else {
        emit_load_immediate(emitter, dest_reg, offset);
        fprintf(emitter->output, "    add %d, 31, %d\n", dest_reg, dest_reg);
    }
}

static void emit_fp_load_word(PowerPcEmitter *emitter, int dest_reg, int32_t_c89 offset) {
    if (offset >= -32768 && offset <= 32767) {
        fprintf(emitter->output, "    lwz %d, %ld(31)\n", dest_reg, (long)offset);
    } else {
        emit_load_immediate(emitter, 12, offset);
        fprintf(emitter->output, "    add 12, 31, 12\n");
        fprintf(emitter->output, "    lwz %d, 0(12)\n", dest_reg);
    }
}

static void emit_fp_store_word(PowerPcEmitter *emitter, int src_reg, int32_t_c89 offset) {
    if (offset >= -32768 && offset <= 32767) {
        fprintf(emitter->output, "    stw %d, %ld(31)\n", src_reg, (long)offset);
    } else {
        emit_load_immediate(emitter, 12, offset);
        fprintf(emitter->output, "    add 12, 31, 12\n");
        fprintf(emitter->output, "    stw %d, 0(12)\n", src_reg);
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
    emit_fp_store_word(emitter, reg, offset);
    emitter->temp_depth += 1;
}

static void emit_push_r3(PowerPcEmitter *emitter) {
    emit_push_reg(emitter, 3);
}

static void emit_pop_into(PowerPcEmitter *emitter, int reg) {
    int32_t_c89 offset;
    emitter->temp_depth -= 1;
    offset = emitter->temp_base_offset + emitter->temp_depth * 4;
    emit_fp_load_word(emitter, reg, offset);
}

static void emit_push_f1(PowerPcEmitter *emitter) {
    int32_t_c89 offset = emitter->temp_base_offset + emitter->temp_depth * 4;
    if (emitter->temp_depth + 2 > TEMP_STACK_SLOT_COUNT) {
        SourceLocation loc;
        loc.file_path = "<codegen>";
        loc.line_number = 0;
        loc.column_number = 0;
        diagnostic_report_error(emitter->diagnostics, loc,
                                "expression temporary stack overflow");
        return;
    }
    if (offset >= -32768 && offset <= 32767) {
        fprintf(emitter->output, "    stfd 1, %ld(31)\n", (long)offset);
    } else {
        emit_load_immediate(emitter, 12, offset);
        fprintf(emitter->output, "    add 12, 31, 12\n");
        fprintf(emitter->output, "    stfd 1, 0(12)\n");
    }
    emitter->temp_depth += 2;
}

static void emit_pop_fp_into(PowerPcEmitter *emitter, int freg) {
    int32_t_c89 offset;
    emitter->temp_depth -= 2;
    offset = emitter->temp_base_offset + emitter->temp_depth * 4;
    if (offset >= -32768 && offset <= 32767) {
        fprintf(emitter->output, "    lfd %d, %ld(31)\n", freg, (long)offset);
    } else {
        emit_load_immediate(emitter, 12, offset);
        fprintf(emitter->output, "    add 12, 31, 12\n");
        fprintf(emitter->output, "    lfd %d, 0(12)\n", freg);
    }
}

static void emit_load_from_addr_reg(PowerPcEmitter *emitter,
                                    int dest_reg,
                                    int addr_reg,
                                    int32_t_c89 disp,
                                    const SemanticType *type) {
    uint32_t_c89 size = (type != NULL) ? type->size_bytes : 4U;

    if (disp > 32750 || disp < -32768) {
        emit_load_immediate(emitter, 12, disp);
        fprintf(emitter->output, "    add 12, %d, 12\n", addr_reg);
        addr_reg = 12;
        disp = 0;
    }

    if (type_is_float(type)) {
        if (type_is_f16(type)) {
            emitter->uses_f16_helpers = BOOL_TRUE;
            fprintf(emitter->output, "    lhz 3, %ld(%d)\n", (long)disp, addr_reg);
            fprintf(emitter->output, "    bl .__zig_f16_to_f32\n");
            fprintf(emitter->output, "    nop\n");
        } else if (type_is_f80(type)) {
            int base = addr_reg;
            emitter->uses_f80_helpers = BOOL_TRUE;
            if (addr_reg != 31 && addr_reg != 11) {
                fprintf(emitter->output, "    mr 11, %d\n", addr_reg);
                base = 11;
            }
            fprintf(emitter->output, "    lwz 3, %ld(%d)\n", (long)disp, base);
            fprintf(emitter->output, "    lwz 4, %ld(%d)\n", (long)(disp + 4), base);
            fprintf(emitter->output, "    lhz 5, %ld(%d)\n", (long)(disp + 8), base);
            fprintf(emitter->output, "    bl .__zig_f80_to_f64\n");
            fprintf(emitter->output, "    nop\n");
        } else if (type_is_f128(type)) {
            int base = addr_reg;
            emitter->uses_f128_helpers = BOOL_TRUE;
            if (addr_reg != 31 && addr_reg != 11) {
                fprintf(emitter->output, "    mr 11, %d\n", addr_reg);
                base = 11;
            }
            fprintf(emitter->output, "    lwz 3, %ld(%d)\n", (long)disp, base);
            fprintf(emitter->output, "    lwz 4, %ld(%d)\n", (long)(disp + 4), base);
            fprintf(emitter->output, "    lwz 5, %ld(%d)\n", (long)(disp + 8), base);
            fprintf(emitter->output, "    lwz 6, %ld(%d)\n", (long)(disp + 12), base);
            fprintf(emitter->output, "    bl .__zig_f128_to_f64\n");
            fprintf(emitter->output, "    nop\n");
        } else if (type_is_f32(type)) {
            fprintf(emitter->output, "    lfs 1, %ld(%d)\n", (long)disp, addr_reg);
        } else {
            fprintf(emitter->output, "    lfd 1, %ld(%d)\n", (long)disp, addr_reg);
        }
        return;
    }

    if (type_is_three_word(type)) {
        if (dest_reg == addr_reg) {
            fprintf(emitter->output, "    mr 11, %d\n", addr_reg);
            fprintf(emitter->output, "    lwz %d, %ld(11)\n", dest_reg, (long)disp);
            fprintf(emitter->output, "    lwz %d, %ld(11)\n", dest_reg + 1, (long)(disp + 4));
            fprintf(emitter->output, "    lwz %d, %ld(11)\n", dest_reg + 2, (long)(disp + 8));
        } else {
            fprintf(emitter->output, "    lwz %d, %ld(%d)\n", dest_reg, (long)disp, addr_reg);
            fprintf(emitter->output, "    lwz %d, %ld(%d)\n", dest_reg + 1, (long)(disp + 4), addr_reg);
            fprintf(emitter->output, "    lwz %d, %ld(%d)\n", dest_reg + 2, (long)(disp + 8), addr_reg);
        }
        return;
    }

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

    if (disp > 32750 || disp < -32768) {
        emit_load_immediate(emitter, 12, disp);
        fprintf(emitter->output, "    add 12, %d, 12\n", addr_reg);
        addr_reg = 12;
        disp = 0;
    }

    if (type_is_float(type)) {
        if (type_is_f16(type)) {
            emitter->uses_f16_helpers = BOOL_TRUE;
            if (addr_reg != 31) {
                emit_push_reg(emitter, addr_reg);
            }
            fprintf(emitter->output, "    bl .__zig_f32_to_f16\n");
            fprintf(emitter->output, "    nop\n");
            if (addr_reg != 31) {
                emit_pop_into(emitter, 11);
                fprintf(emitter->output, "    sth 3, %ld(11)\n", (long)disp);
            } else {
                fprintf(emitter->output, "    sth 3, %ld(31)\n", (long)disp);
            }
        } else if (type_is_f80(type)) {
            int base = 31;
            emitter->uses_f80_helpers = BOOL_TRUE;
            if (addr_reg != 31) {
                emit_push_reg(emitter, addr_reg);
            }
            fprintf(emitter->output, "    bl .__zig_f64_to_f80\n");
            fprintf(emitter->output, "    nop\n");
            if (addr_reg != 31) {
                emit_pop_into(emitter, 11);
                base = 11;
            }
            fprintf(emitter->output, "    stw 3, %ld(%d)\n", (long)disp, base);
            fprintf(emitter->output, "    stw 4, %ld(%d)\n", (long)(disp + 4), base);
            fprintf(emitter->output, "    sth 5, %ld(%d)\n", (long)(disp + 8), base);
            fprintf(emitter->output, "    li 6, 0\n");
            fprintf(emitter->output, "    sth 6, %ld(%d)\n", (long)(disp + 10), base);
            fprintf(emitter->output, "    stw 6, %ld(%d)\n", (long)(disp + 12), base);
        } else if (type_is_f128(type)) {
            int base = 31;
            emitter->uses_f128_helpers = BOOL_TRUE;
            if (addr_reg != 31) {
                emit_push_reg(emitter, addr_reg);
            }
            fprintf(emitter->output, "    bl .__zig_f64_to_f128\n");
            fprintf(emitter->output, "    nop\n");
            if (addr_reg != 31) {
                emit_pop_into(emitter, 11);
                base = 11;
            }
            fprintf(emitter->output, "    stw 3, %ld(%d)\n", (long)disp, base);
            fprintf(emitter->output, "    stw 4, %ld(%d)\n", (long)(disp + 4), base);
            fprintf(emitter->output, "    stw 5, %ld(%d)\n", (long)(disp + 8), base);
            fprintf(emitter->output, "    stw 6, %ld(%d)\n", (long)(disp + 12), base);
        } else if (type_is_f32(type)) {
            fprintf(emitter->output, "    stfs 1, %ld(%d)\n", (long)disp, addr_reg);
        } else {
            fprintf(emitter->output, "    stfd 1, %ld(%d)\n", (long)disp, addr_reg);
        }
        return;
    }

    if (type_is_three_word(type)) {
        fprintf(emitter->output, "    stw %d, %ld(%d)\n", val_reg, (long)disp, addr_reg);
        fprintf(emitter->output, "    stw %d, %ld(%d)\n", val_reg + 1, (long)(disp + 4), addr_reg);
        fprintf(emitter->output, "    stw %d, %ld(%d)\n", val_reg + 2, (long)(disp + 8), addr_reg);
        return;
    }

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

static void emit_load_frame_addr(PowerPcEmitter *emitter, int dst_reg, int32_t_c89 offset) {
    if (offset >= -32768 && offset <= 32767) {
        fprintf(emitter->output, "    addi %d, 31, %ld\n", dst_reg, (long)offset);
    } else {
        emit_load_immediate(emitter, dst_reg, offset);
        fprintf(emitter->output, "    add %d, 31, %d\n", dst_reg, dst_reg);
    }
}

static void emit_zero_bytes(PowerPcEmitter *emitter, int addr_reg, uint32_t_c89 byte_count) {
    uint32_t_c89 offset = 0U;
    if (byte_count == 0U) {
        return;
    }
    if (byte_count > 32U) {
        uint32_t_c89 words = byte_count / 4U;
        uint32_t_c89 rem = byte_count % 4U;
        uint32_t_c89 lbl_loop = allocate_label(emitter);
        fprintf(emitter->output, "    addi 11, %d, -4\n", addr_reg);
        emit_load_immediate(emitter, 12, (int32_t_c89)words);
        fprintf(emitter->output, "    mtctr 12\n");
        fprintf(emitter->output, "    li 0, 0\n");
        fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_loop);
        fprintf(emitter->output, "    stwu 0, 4(11)\n");
        fprintf(emitter->output, "    bdnz L_%lu\n", (unsigned long)lbl_loop);
        for (offset = 0U; offset < rem; offset += 1U) {
            fprintf(emitter->output, "    stb 0, %lu(11)\n", (unsigned long)(4U + offset));
        }
        return;
    }
    fprintf(emitter->output, "    li 0, 0\n");
    while (offset + 4U <= byte_count) {
        fprintf(emitter->output, "    stw 0, %lu(%d)\n", (unsigned long)offset, addr_reg);
        offset += 4U;
    }
    while (offset < byte_count) {
        fprintf(emitter->output, "    stb 0, %lu(%d)\n", (unsigned long)offset, addr_reg);
        offset += 1U;
    }
}

static void emit_copy_bytes(PowerPcEmitter *emitter,
                            int dst_addr_reg,
                            int src_addr_reg,
                            uint32_t_c89 byte_count) {
    uint32_t_c89 offset = 0U;

    if (byte_count > 64U) {
        uint32_t_c89 words = byte_count / 4U;
        uint32_t_c89 rem = byte_count % 4U;
        uint32_t_c89 lbl_loop = allocate_label(emitter);
        fprintf(emitter->output, "    addi 11, %d, -4\n", dst_addr_reg);
        fprintf(emitter->output, "    addi 12, %d, -4\n", src_addr_reg);
        emit_load_immediate(emitter, 5, (int32_t_c89)words);
        fprintf(emitter->output, "    mtctr 5\n");
        fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_loop);
        fprintf(emitter->output, "    lwzu 5, 4(12)\n");
        fprintf(emitter->output, "    stwu 5, 4(11)\n");
        fprintf(emitter->output, "    bdnz L_%lu\n", (unsigned long)lbl_loop);
        for (offset = 0U; offset < rem; offset += 1U) {
            fprintf(emitter->output, "    lbz 5, %lu(12)\n", (unsigned long)(4U + offset));
            fprintf(emitter->output, "    stb 5, %lu(11)\n", (unsigned long)(4U + offset));
        }
        return;
    }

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
        emit_fp_addr(emitter, dest_reg, offset);
    } else if (sym->kind == SYMBOL_GLOBAL_VARIABLE) {
        fprintf(emitter->output, "    lwz %d, T_g_%.*s(2)\n",
                dest_reg, (int)sym->emitted_name.length, sym->emitted_name.data);
    } else if (sym->kind == SYMBOL_FUNCTION) {
        intern_function_toc(emitter, sym->emitted_name);
        fprintf(emitter->output, "    lwz %d, T_fn_%.*s(2)\n",
                dest_reg, (int)sym->emitted_name.length, sym->emitted_name.data);
    } else {
        emit_load_immediate(emitter, dest_reg, 0);
    }
}

static LoopLabels *find_target_label(PowerPcEmitter *emitter,
                                     StringSlice label,
                                     bool_c89 require_loop) {
    LoopLabels *curr;
    for (curr = emitter->current_loop; curr != NULL; curr = curr->parent) {
        if (label.length > 0U) {
            if (string_slice_equals(curr->label, label)) {
                return curr;
            }
        } else if (!require_loop || !curr->is_block) {
            return curr;
        }
    }
    return NULL;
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
            bool_c89 has_bounds = BOOL_FALSE;
            int32_t_c89 len_slot = 0;

            /* PowerPC 604e fast path: slice in callee-saved GPR pair (rPtr, rLen) */
            if (base_type != NULL && base_type->kind == SEM_TYPE_SLICE &&
                expr->data.index_access.base->kind == EXPR_IDENTIFIER &&
                expr->data.index_access.base->data.identifier.resolved_symbol != NULL &&
                expr->data.index_access.base->data.identifier.resolved_symbol->allocated_reg2 >= 15) {
                SymbolEntry *bsym = expr->data.index_access.base->data.identifier.resolved_symbol;
                int rptr = (int)bsym->allocated_reg;
                int rlen = (int)bsym->allocated_reg2;
                int ridx = 0;
                elem_size = base_type->data.slice.element_type->size_bytes;
                if (expr->data.index_access.index->kind == EXPR_IDENTIFIER &&
                    expr->data.index_access.index->data.identifier.resolved_symbol != NULL &&
                    expr->data.index_access.index->data.identifier.resolved_symbol->allocated_reg >= 14 &&
                    expr->data.index_access.index->data.identifier.resolved_symbol->allocated_reg2 == 0) {
                    ridx = (int)expr->data.index_access.index->data.identifier.resolved_symbol->allocated_reg;
                }
                if (ridx >= 14) {
                    if (!emitter->strip_safety_checks) {
                        uint32_t_c89 lbl_ok = allocate_label(emitter);
                        fprintf(emitter->output, "    cmplw 0, %d, %d\n", ridx, rlen);
                        fprintf(emitter->output, "    blt L_%lu\n", (unsigned long)lbl_ok);
                        fprintf(emitter->output, "    tw 31, 0, 0\n");
                        fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_ok);
                    }
                    if (elem_size == 1U) {
                        fprintf(emitter->output, "    add 3, %d, %d\n", rptr, ridx);
                    } else if (elem_size == 2U) {
                        fprintf(emitter->output, "    rlwinm 3, %d, 1, 0, 30\n", ridx);
                        fprintf(emitter->output, "    add 3, %d, 3\n", rptr);
                    } else if (elem_size == 4U) {
                        fprintf(emitter->output, "    rlwinm 3, %d, 2, 0, 29\n", ridx);
                        fprintf(emitter->output, "    add 3, %d, 3\n", rptr);
                    } else if (elem_size == 8U) {
                        fprintf(emitter->output, "    rlwinm 3, %d, 3, 0, 28\n", ridx);
                        fprintf(emitter->output, "    add 3, %d, 3\n", rptr);
                    } else {
                        emit_load_immediate(emitter, 3, (int32_t_c89)elem_size);
                        fprintf(emitter->output, "    mullw 3, %d, 3\n", ridx);
                        fprintf(emitter->output, "    add 3, %d, 3\n", rptr);
                    }
                } else {
                    emit_expression(emitter, expr->data.index_access.index);
                    if (!emitter->strip_safety_checks) {
                        uint32_t_c89 lbl_ok = allocate_label(emitter);
                        fprintf(emitter->output, "    cmplw 0, 3, %d\n", rlen);
                        fprintf(emitter->output, "    blt L_%lu\n", (unsigned long)lbl_ok);
                        fprintf(emitter->output, "    tw 31, 0, 0\n");
                        fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_ok);
                    }
                    if (elem_size == 2U) {
                        fprintf(emitter->output, "    rlwinm 3, 3, 1, 0, 30\n");
                    } else if (elem_size == 4U) {
                        fprintf(emitter->output, "    rlwinm 3, 3, 2, 0, 29\n");
                    } else if (elem_size == 8U) {
                        fprintf(emitter->output, "    rlwinm 3, 3, 3, 0, 28\n");
                    } else if (elem_size != 1U) {
                        emit_load_immediate(emitter, 4, (int32_t_c89)elem_size);
                        fprintf(emitter->output, "    mullw 3, 3, 4\n");
                    }
                    fprintf(emitter->output, "    add 3, %d, 3\n", rptr);
                }
                break;
            }

            /* PowerPC 604e fast path: unchecked local slice[reg] with zero temp spills */
            if (emitter->strip_safety_checks &&
                base_type != NULL && base_type->kind == SEM_TYPE_SLICE &&
                expr->data.index_access.base->kind == EXPR_IDENTIFIER &&
                expr->data.index_access.base->data.identifier.resolved_symbol != NULL &&
                (expr->data.index_access.base->data.identifier.resolved_symbol->kind == SYMBOL_LOCAL_VARIABLE ||
                 expr->data.index_access.base->data.identifier.resolved_symbol->kind == SYMBOL_PARAMETER) &&
                expr->data.index_access.index->kind == EXPR_IDENTIFIER &&
                expr->data.index_access.index->data.identifier.resolved_symbol != NULL &&
                expr->data.index_access.index->data.identifier.resolved_symbol->allocated_reg >= 14) {
                SymbolEntry *bsym = expr->data.index_access.base->data.identifier.resolved_symbol;
                int ridx = (int)expr->data.index_access.index->data.identifier.resolved_symbol->allocated_reg;
                elem_size = base_type->data.slice.element_type->size_bytes;
                emit_fp_load_word(emitter, 4, AIX_LOCAL_BASE_OFFSET + bsym->stack_offset);
                if (elem_size == 1U) {
                    fprintf(emitter->output, "    add 3, 4, %d\n", ridx);
                } else if (elem_size == 2U) {
                    fprintf(emitter->output, "    rlwinm 3, %d, 1, 0, 30\n", ridx);
                    fprintf(emitter->output, "    add 3, 4, 3\n");
                } else if (elem_size == 4U) {
                    fprintf(emitter->output, "    rlwinm 3, %d, 2, 0, 29\n", ridx);
                    fprintf(emitter->output, "    add 3, 4, 3\n");
                } else if (elem_size == 8U) {
                    fprintf(emitter->output, "    rlwinm 3, %d, 3, 0, 28\n", ridx);
                    fprintf(emitter->output, "    add 3, 4, 3\n");
                } else {
                    emit_load_immediate(emitter, 3, (int32_t_c89)elem_size);
                    fprintf(emitter->output, "    mullw 3, %d, 3\n", ridx);
                    fprintf(emitter->output, "    add 3, 4, 3\n");
                }
                break;
            }

            if (base_type != NULL && (base_type->kind == SEM_TYPE_ARRAY || base_type->kind == SEM_TYPE_VECTOR)) {
                elem_size = base_type->data.array.element_type->size_bytes;
                emit_lvalue_address(emitter, expr->data.index_access.base);
                emit_push_r3(emitter);
                if (!emitter->strip_safety_checks) {
                    emit_load_immediate(emitter, 3, (int32_t_c89)base_type->data.array.length);
                    len_slot = emitter->temp_base_offset + emitter->temp_depth * 4;
                    emit_push_r3(emitter);
                    has_bounds = BOOL_TRUE;
                }
            } else if (base_type != NULL && base_type->kind == SEM_TYPE_POINTER) {
                elem_size = base_type->data.pointer.element_type->size_bytes;
                emit_expression(emitter, expr->data.index_access.base);
                emit_push_r3(emitter);
            } else if (base_type != NULL && base_type->kind == SEM_TYPE_SLICE) {
                elem_size = base_type->data.slice.element_type->size_bytes;
                emit_expression(emitter, expr->data.index_access.base);
                emit_push_r3(emitter);
                if (!emitter->strip_safety_checks) {
                    len_slot = emitter->temp_base_offset + emitter->temp_depth * 4;
                    emit_push_reg(emitter, 4);
                    has_bounds = BOOL_TRUE;
                }
            } else {
                emit_load_immediate(emitter, 3, 0);
                emit_push_r3(emitter);
            }
            emit_expression(emitter, expr->data.index_access.index);
            if (has_bounds) {
                uint32_t_c89 lbl_ok = allocate_label(emitter);
                emit_fp_load_word(emitter, 4, len_slot);
                fprintf(emitter->output, "    cmplw 0, 3, 4\n");
                fprintf(emitter->output, "    blt L_%lu\n", (unsigned long)lbl_ok);
                fprintf(emitter->output, "    tw 31, 0, 0\n");
                fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_ok);
                emitter->temp_depth -= 1;
            }
            if (elem_size != 1U) {
                emit_load_immediate(emitter, 4, (int32_t_c89)elem_size);
                fprintf(emitter->output, "    mullw 3, 3, 4\n");
            }
            emit_pop_into(emitter, 4);
            fprintf(emitter->output, "    add 3, 4, 3\n");
            break;
        }

        case EXPR_FIELD_ACCESS: {
            SemanticType *base_type;
            int32_t_c89 field_offset;

            if (expr->data.field_access.resolved_module_symbol != NULL) {
                emit_symbol_address(emitter, expr->data.field_access.resolved_module_symbol, 3);
                break;
            }
            base_type = expr->data.field_access.base->resolved_type;
            field_offset = expr->data.field_access.resolved_offset;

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

        case EXPR_CALL:
        case EXPR_STRUCT_INITIALIZER:
        case EXPR_ARRAY_INITIALIZER:
        case EXPR_BUILTIN_CALL: {
            if (expr->resolved_type != NULL && expr->resolved_type->size_bytes > 0U) {
                int32_t_c89 tmp_off = emitter->temp_base_offset + emitter->temp_depth * 4;
                uint32_t_c89 words = (expr->resolved_type->size_bytes + 3U) / 4U;
                emitter->temp_depth += (int32_t_c89)words;
                emit_initializer_into_addr(emitter, expr, tmp_off, expr->resolved_type);
                emit_load_frame_addr(emitter, 3, tmp_off);
                break;
            }
            diagnostic_report_error(emitter->diagnostics, expr->location,
                                    "expression is not addressable");
            emit_load_immediate(emitter, 3, 0);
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
        target_type != NULL &&
        (target_type->kind == SEM_TYPE_STRUCT || target_type->kind == SEM_TYPE_UNION)) {
        FieldInitializer *finit;
        SemanticStructField *fields = (target_type->kind == SEM_TYPE_STRUCT)
                                          ? target_type->data.struct_type.first_field
                                          : target_type->data.union_type.first_field;
        emit_load_frame_addr(emitter, 11, local_frame_offset);
        emit_zero_bytes(emitter, 11, target_type->size_bytes);
        for (finit = init_expr->data.struct_init.first_field; finit != NULL; finit = finit->next) {
            SemanticStructField *sfield;
            for (sfield = fields; sfield != NULL; sfield = sfield->next) {
                if (string_slice_equals(sfield->name, finit->field_name)) {
                    int32_t_c89 foff = local_frame_offset + (int32_t_c89)sfield->byte_offset;
                    if (target_type->kind == SEM_TYPE_UNION && target_type->data.union_type.is_tagged) {
                        emit_load_immediate(emitter, 3, sfield->tag_value);
                        fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)local_frame_offset);
                    }
                    if (sfield->field_type->kind == SEM_TYPE_VOID) {
                        /* void union payload */
                    } else if (sfield->field_type->kind == SEM_TYPE_STRUCT ||
                               sfield->field_type->kind == SEM_TYPE_UNION ||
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

    if (init_expr->kind == EXPR_BUILTIN_CALL &&
        string_slice_equals_cstr(init_expr->data.builtin_call.builtin_name, "@splat") &&
        target_type != NULL &&
        (target_type->kind == SEM_TYPE_ARRAY || target_type->kind == SEM_TYPE_VECTOR) &&
        init_expr->data.builtin_call.first_arg != NULL) {
        SemanticType *elem_type = target_type->data.array.element_type;
        uint32_t_c89 len = target_type->data.array.length;
        uint32_t_c89 idx;
        bool_c89 can_loop = (len > 8U &&
                             !type_is_f16(elem_type) && !type_is_f80(elem_type) && !type_is_f128(elem_type) &&
                             !type_is_two_word(elem_type) && !type_is_three_word(elem_type) &&
                             !type_is_128_int(elem_type) &&
                             elem_type->kind != SEM_TYPE_STRUCT &&
                             elem_type->kind != SEM_TYPE_UNION &&
                             elem_type->kind != SEM_TYPE_ARRAY &&
                             elem_type->kind != SEM_TYPE_VECTOR) ? BOOL_TRUE : BOOL_FALSE;

        emit_expression_as_type(emitter, init_expr->data.builtin_call.first_arg->expression, elem_type);
        if (can_loop) {
            uint32_t_c89 lbl_splat = allocate_label(emitter);
            uint32_t_c89 esz = elem_type->size_bytes;
            emit_load_frame_addr(emitter, 11, local_frame_offset - (int32_t_c89)esz);
            emit_load_immediate(emitter, 12, (int32_t_c89)len);
            fprintf(emitter->output, "    mtctr 12\n");
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_splat);
            if (type_is_float(elem_type)) {
                fprintf(emitter->output, "    %s 1, %lu(11)\n",
                        type_is_f32(elem_type) ? "stfsu" : "stfdu", (unsigned long)esz);
            } else if (esz == 1U) {
                fprintf(emitter->output, "    stbu 3, 1(11)\n");
            } else if (esz == 2U) {
                fprintf(emitter->output, "    sthu 3, 2(11)\n");
            } else {
                fprintf(emitter->output, "    stwu 3, 4(11)\n");
            }
            fprintf(emitter->output, "    bdnz L_%lu\n", (unsigned long)lbl_splat);
        } else {
            for (idx = 0U; idx < len; idx += 1U) {
                int32_t_c89 eoff = local_frame_offset + (int32_t_c89)(idx * elem_type->size_bytes);
                emit_store_to_addr_reg(emitter, 3, 31, eoff, elem_type);
            }
        }
        return;
    }

    if (init_expr->kind == EXPR_ARRAY_INITIALIZER &&
        target_type != NULL && target_type->kind == SEM_TYPE_STRUCT &&
        target_type->data.struct_type.is_tuple) {
        ExpressionListItem *item = init_expr->data.array_init.first_elem;
        SemanticStructField *sf = target_type->data.struct_type.first_field;
        while (item != NULL && sf != NULL) {
            int32_t_c89 foff = local_frame_offset + (int32_t_c89)sf->byte_offset;
            if (sf->field_type->kind == SEM_TYPE_STRUCT ||
                sf->field_type->kind == SEM_TYPE_UNION ||
                sf->field_type->kind == SEM_TYPE_ARRAY) {
                emit_initializer_into_addr(emitter, item->expression, foff, sf->field_type);
            } else {
                emit_expression_as_type(emitter, item->expression, sf->field_type);
                emit_store_to_addr_reg(emitter, 3, 31, foff, sf->field_type);
            }
            item = item->next;
            sf = sf->next;
        }
        return;
    }

    if (init_expr->kind == EXPR_ARRAY_INITIALIZER &&
        target_type != NULL &&
        (target_type->kind == SEM_TYPE_ARRAY || target_type->kind == SEM_TYPE_VECTOR)) {
        ExpressionListItem *item;
        uint32_t_c89 index = 0U;
        SemanticType *elem_type = target_type->data.array.element_type;

        for (item = init_expr->data.array_init.first_elem; item != NULL; item = item->next) {
            int32_t_c89 eoff = local_frame_offset + (int32_t_c89)(index * elem_type->size_bytes);
            if (elem_type->kind == SEM_TYPE_STRUCT ||
                elem_type->kind == SEM_TYPE_UNION ||
                elem_type->kind == SEM_TYPE_ARRAY ||
                elem_type->kind == SEM_TYPE_VECTOR) {
                emit_initializer_into_addr(emitter, item->expression, eoff, elem_type);
            } else {
                emit_expression_as_type(emitter, item->expression, elem_type);
                emit_store_to_addr_reg(emitter, 3, 31, eoff, elem_type);
            }
            index += 1U;
        }
        return;
    }

    /* Element-wise vector binary ops stored directly into destination */
    if (init_expr->kind == EXPR_BINARY &&
        target_type != NULL && target_type->kind == SEM_TYPE_VECTOR) {
        uint32_t_c89 len = target_type->data.array.length;
        SemanticType *elem_t = target_type->data.array.element_type;
        uint32_t_c89 esz = elem_t->size_bytes;
        uint32_t_c89 i;
        int32_t_c89 lslot = emitter->temp_base_offset + emitter->temp_depth * 4;
        int32_t_c89 rslot;

        emit_lvalue_address(emitter, init_expr->data.binary.left);
        emit_push_r3(emitter);
        rslot = emitter->temp_base_offset + emitter->temp_depth * 4;
        emit_lvalue_address(emitter, init_expr->data.binary.right);
        emit_push_r3(emitter);

        for (i = 0U; i < len; i += 1U) {
            int32_t_c89 disp = (int32_t_c89)(i * esz);
            fprintf(emitter->output, "    lwz 11, %ld(31)\n", (long)lslot);
            emit_load_from_addr_reg(emitter, 3, 11, disp, elem_t);
            fprintf(emitter->output, "    lwz 12, %ld(31)\n", (long)rslot);
            emit_load_from_addr_reg(emitter, 4, 12, disp, elem_t);
            switch (init_expr->data.binary.op) {
                case BINARY_ADD:
                case BINARY_ADD_WRAP:      fprintf(emitter->output, "    add 3, 3, 4\n"); break;
                case BINARY_SUBTRACT:
                case BINARY_SUBTRACT_WRAP: fprintf(emitter->output, "    subf 3, 4, 3\n"); break;
                case BINARY_MULTIPLY:
                case BINARY_MULTIPLY_WRAP: fprintf(emitter->output, "    mullw 3, 3, 4\n"); break;
                case BINARY_BITWISE_AND:   fprintf(emitter->output, "    and 3, 3, 4\n"); break;
                case BINARY_BITWISE_OR:    fprintf(emitter->output, "    or 3, 3, 4\n"); break;
                case BINARY_BITWISE_XOR:   fprintf(emitter->output, "    xor 3, 3, 4\n"); break;
                default: break;
            }
            emit_store_to_addr_reg(emitter, 3, 31, local_frame_offset + disp, elem_t);
        }
        emitter->temp_depth -= 2;
        return;
    }

    /* 128-bit integer initialization and binary arithmetic */
    if (type_is_128_int(target_type)) {
        if (init_expr->kind == EXPR_INTEGER_LITERAL) {
            emit_load_immediate(emitter, 3, 0);
            fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)local_frame_offset);
            fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)(local_frame_offset + 4));
            emit_load_immediate(emitter, 3, (int32_t_c89)init_expr->data.integer_literal.value_hi);
            fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)(local_frame_offset + 8));
            emit_load_immediate(emitter, 3, (int32_t_c89)init_expr->data.integer_literal.value_lo);
            fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)(local_frame_offset + 12));
            return;
        }
        if (init_expr->kind == EXPR_BINARY) {
            int32_t_c89 lslot = emitter->temp_base_offset + emitter->temp_depth * 4;
            int32_t_c89 rslot;
            emit_lvalue_address(emitter, init_expr->data.binary.left);
            emit_push_r3(emitter);
            rslot = emitter->temp_base_offset + emitter->temp_depth * 4;
            emit_lvalue_address(emitter, init_expr->data.binary.right);
            emit_push_r3(emitter);

            fprintf(emitter->output, "    lwz 11, %ld(31)\n", (long)lslot);
            fprintf(emitter->output, "    lwz 12, %ld(31)\n", (long)rslot);
            if (init_expr->data.binary.op == BINARY_ADD || init_expr->data.binary.op == BINARY_ADD_WRAP) {
                fprintf(emitter->output, "    lwz 3, 12(11)\n    lwz 4, 12(12)\n    addc 5, 3, 4\n    stw 5, %ld(31)\n", (long)(local_frame_offset + 12));
                fprintf(emitter->output, "    lwz 3, 8(11)\n    lwz 4, 8(12)\n    adde 5, 3, 4\n    stw 5, %ld(31)\n", (long)(local_frame_offset + 8));
                fprintf(emitter->output, "    lwz 3, 4(11)\n    lwz 4, 4(12)\n    adde 5, 3, 4\n    stw 5, %ld(31)\n", (long)(local_frame_offset + 4));
                fprintf(emitter->output, "    lwz 3, 0(11)\n    lwz 4, 0(12)\n    adde 5, 3, 4\n    stw 5, %ld(31)\n", (long)local_frame_offset);
            } else if (init_expr->data.binary.op == BINARY_SUBTRACT || init_expr->data.binary.op == BINARY_SUBTRACT_WRAP) {
                fprintf(emitter->output, "    lwz 3, 12(11)\n    lwz 4, 12(12)\n    subfc 5, 4, 3\n    stw 5, %ld(31)\n", (long)(local_frame_offset + 12));
                fprintf(emitter->output, "    lwz 3, 8(11)\n    lwz 4, 8(12)\n    subfe 5, 4, 3\n    stw 5, %ld(31)\n", (long)(local_frame_offset + 8));
                fprintf(emitter->output, "    lwz 3, 4(11)\n    lwz 4, 4(12)\n    subfe 5, 4, 3\n    stw 5, %ld(31)\n", (long)(local_frame_offset + 4));
                fprintf(emitter->output, "    lwz 3, 0(11)\n    lwz 4, 0(12)\n    subfe 5, 4, 3\n    stw 5, %ld(31)\n", (long)local_frame_offset);
            } else if (init_expr->data.binary.op == BINARY_MULTIPLY || init_expr->data.binary.op == BINARY_MULTIPLY_WRAP) {
                emitter->uses_int128_mul = BOOL_TRUE;
                emit_fp_addr(emitter, 3, local_frame_offset);
                emit_fp_load_word(emitter, 4, lslot);
                emit_fp_load_word(emitter, 5, rslot);
                fprintf(emitter->output, "    bl .__zig_mul128\n");
                fprintf(emitter->output, "    nop\n");
            } else if (init_expr->data.binary.op == BINARY_DIVIDE || init_expr->data.binary.op == BINARY_REMAINDER) {
                int mode = (init_expr->data.binary.op == BINARY_REMAINDER) ? 1 : 0;
                if (type_is_signed_int(target_type)) {
                    mode += 2;
                }
                emitter->uses_int128_div = BOOL_TRUE;
                emit_fp_addr(emitter, 3, local_frame_offset);
                emit_fp_load_word(emitter, 4, lslot);
                emit_fp_load_word(emitter, 5, rslot);
                fprintf(emitter->output, "    li 6, %d\n", mode);
                fprintf(emitter->output, "    bl .__zig_divmod128\n");
                fprintf(emitter->output, "    nop\n");
            } else {
                const char *bw = (init_expr->data.binary.op == BINARY_BITWISE_AND) ? "and" :
                                 (init_expr->data.binary.op == BINARY_BITWISE_OR)  ? "or"  : "xor";
                int w;
                for (w = 0; w < 16; w += 4) {
                    fprintf(emitter->output, "    lwz 3, %d(11)\n    lwz 4, %d(12)\n    %s 5, 3, 4\n    stw 5, %ld(31)\n",
                            w, w, bw, (long)(local_frame_offset + w));
                }
            }
            emitter->temp_depth -= 2;
            return;
        }
        if (init_expr->resolved_type != NULL && !type_is_128_int(init_expr->resolved_type)) {
            emit_expression(emitter, init_expr);
            if (type_is_64_int(init_expr->resolved_type)) {
                if (type_is_signed_int(init_expr->resolved_type)) {
                    fprintf(emitter->output, "    srawi 5, 3, 31\n");
                } else {
                    fprintf(emitter->output, "    li 5, 0\n");
                }
                fprintf(emitter->output, "    stw 5, %ld(31)\n", (long)local_frame_offset);
                fprintf(emitter->output, "    stw 5, %ld(31)\n", (long)(local_frame_offset + 4));
                fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)(local_frame_offset + 8));
                fprintf(emitter->output, "    stw 4, %ld(31)\n", (long)(local_frame_offset + 12));
            } else {
                if (type_is_signed_int(init_expr->resolved_type)) {
                    fprintf(emitter->output, "    srawi 5, 3, 31\n");
                } else {
                    fprintf(emitter->output, "    li 5, 0\n");
                }
                fprintf(emitter->output, "    stw 5, %ld(31)\n", (long)local_frame_offset);
                fprintf(emitter->output, "    stw 5, %ld(31)\n", (long)(local_frame_offset + 4));
                fprintf(emitter->output, "    stw 5, %ld(31)\n", (long)(local_frame_offset + 8));
                fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)(local_frame_offset + 12));
            }
            return;
        }
    }

    if (target_type != NULL &&
        (target_type->kind == SEM_TYPE_STRUCT ||
         target_type->kind == SEM_TYPE_UNION ||
         target_type->kind == SEM_TYPE_ARRAY ||
         target_type->kind == SEM_TYPE_VECTOR ||
         type_is_128_int(target_type))) {
        if (init_expr->kind == EXPR_CALL) {
            emitter->pending_call_sret_frame_offset = local_frame_offset;
            emit_expression(emitter, init_expr);
            emitter->pending_call_sret_frame_offset = -1;
            return;
        }
        if ((init_expr->kind == EXPR_TRY || init_expr->kind == EXPR_CATCH || init_expr->kind == EXPR_ORELSE) &&
            target_type->size_bytes <= 4U) {
            emit_expression_as_type(emitter, init_expr, target_type);
            fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)local_frame_offset);
            return;
        }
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
 * Coerced expression emission (handles ?T, !T, and 32->64 widening)
 * -------------------------------------------------------------------------- */

static void emit_mask_narrow_int(PowerPcEmitter *emitter, const SemanticType *type) {
    uint32_t_c89 bits;
    bool_c89 is_signed;

    if (type == NULL || type->kind != SEM_TYPE_INTEGER) {
        return;
    }
    bits = type->data.integer.bit_width;
    is_signed = type->data.integer.is_signed;
    if (bits >= 32U) {
        return;
    }
    if (bits == 8U && is_signed) {
        fprintf(emitter->output, "    extsb 3, 3\n");
    } else if (bits == 16U && is_signed) {
        fprintf(emitter->output, "    extsh 3, 3\n");
    } else if (!is_signed) {
        fprintf(emitter->output, "    rlwinm 3, 3, 0, %lu, 31\n", (unsigned long)(32U - bits));
    } else {
        uint32_t_c89 sh = 32U - bits;
        fprintf(emitter->output, "    rlwinm 3, 3, %lu, 0, %lu\n",
                (unsigned long)sh, (unsigned long)(bits - 1U));
        fprintf(emitter->output, "    srawi 3, 3, %lu\n", (unsigned long)sh);
    }
}

static void emit_expression_as_type(PowerPcEmitter *emitter,
                                    Expression *expr,
                                    const SemanticType *target_type) {
    if (target_type != NULL && target_type->kind == SEM_TYPE_SLICE &&
        expr->kind == EXPR_STRING_LITERAL) {
        uint32_t_c89 str_id = intern_string_literal(emitter,
                                                    expr->data.string_literal.bytes,
                                                    expr->data.string_literal.length);
        fprintf(emitter->output, "    lwz 3, T_str_%lu(2)\n", (unsigned long)str_id);
        emit_load_immediate(emitter, 4, (int32_t_c89)expr->data.string_literal.length);
        return;
    }

    if (target_type != NULL && target_type->kind == SEM_TYPE_OPTIONAL) {
        bool_c89 is_three = type_is_three_word(target_type);
        if (expr->kind == EXPR_NULL_LITERAL) {
            emit_load_immediate(emitter, 3, 0);
            if (!target_type->data.optional_type.is_null_pointer_opt) {
                emit_load_immediate(emitter, 4, 0);
                if (is_three) {
                    emit_load_immediate(emitter, 5, 0);
                }
            }
            return;
        }
        if (expr->resolved_type != NULL && expr->resolved_type->kind == SEM_TYPE_OPTIONAL) {
            emit_expression(emitter, expr);
            return;
        }
        emit_expression(emitter, expr);
        if (!target_type->data.optional_type.is_null_pointer_opt) {
            emit_load_immediate(emitter, is_three ? 5 : 4, 1);
        }
        return;
    }

    if (target_type != NULL && target_type->kind == SEM_TYPE_ERROR_UNION) {
        bool_c89 is_three = type_is_three_word(target_type);
        if (expr->resolved_type != NULL && expr->resolved_type->kind == SEM_TYPE_ERROR_SET) {
            emit_expression(emitter, expr);
            if (is_three) {
                fprintf(emitter->output, "    mr 5, 3\n");
                emit_load_immediate(emitter, 3, 0);
                emit_load_immediate(emitter, 4, 0);
            } else {
                fprintf(emitter->output, "    mr 4, 3\n");
                emit_load_immediate(emitter, 3, 0);
            }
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
        if (expr->kind == EXPR_STRUCT_INITIALIZER &&
            target_type->data.error_union.payload_type != NULL &&
            target_type->data.error_union.payload_type->size_bytes <= 4U) {
            int32_t_c89 tmp_off = emitter->temp_base_offset + emitter->temp_depth * 4;
            emitter->temp_depth += 1;
            emit_initializer_into_addr(emitter, expr, tmp_off, target_type->data.error_union.payload_type);
            fprintf(emitter->output, "    lwz 3, %ld(31)\n", (long)tmp_off);
            emitter->temp_depth -= 1;
            emit_load_immediate(emitter, is_three ? 5 : 4, 0);
            return;
        }
        emit_expression(emitter, expr);
        emit_load_immediate(emitter, is_three ? 5 : 4, 0);
        return;
    }

    if (type_is_64_int(target_type) && expr->resolved_type != NULL &&
        !type_is_64_int(expr->resolved_type)) {
        emit_expression(emitter, expr);
        fprintf(emitter->output, "    mr 4, 3\n");
        if (type_is_signed_int(expr->resolved_type)) {
            fprintf(emitter->output, "    srawi 3, 4, 31\n");
        } else {
            fprintf(emitter->output, "    li 3, 0\n");
        }
        return;
    }

    if (target_type != NULL && target_type->kind == SEM_TYPE_INTEGER &&
        target_type->data.integer.bit_width <= 64U &&
        expr->resolved_type != NULL && type_is_128_int(expr->resolved_type)) {
        emit_lvalue_address(emitter, expr);
        if (target_type->data.integer.bit_width == 64U) {
            fprintf(emitter->output, "    mr 11, 3\n");
            fprintf(emitter->output, "    lwz 3, 8(11)\n");
            fprintf(emitter->output, "    lwz 4, 12(11)\n");
        } else {
            fprintf(emitter->output, "    lwz 3, 12(3)\n");
        }
        return;
    }

    if (target_type != NULL && target_type->kind == SEM_TYPE_INTEGER &&
        target_type->data.integer.bit_width <= 32U &&
        expr->resolved_type != NULL && type_is_64_int(expr->resolved_type)) {
        emit_expression(emitter, expr);
        fprintf(emitter->output, "    mr 3, 4\n");
        return;
    }

    emit_expression(emitter, expr);
}

/* --------------------------------------------------------------------------
 * 64-bit integer and floating-point helpers
 * -------------------------------------------------------------------------- */

static void emit_binary_64(PowerPcEmitter *emitter, Expression *expr) {
    BinaryOperator op = expr->data.binary.op;
    bool_c89 is_signed = type_is_signed_int(expr->data.binary.left->resolved_type);

    emit_expression_as_type(emitter, expr->data.binary.left, expr->data.binary.left->resolved_type);
    emit_push_reg(emitter, 3);
    emit_push_reg(emitter, 4);
    emit_expression_as_type(emitter, expr->data.binary.right, expr->data.binary.left->resolved_type);
    fprintf(emitter->output, "    mr 5, 3\n");
    fprintf(emitter->output, "    mr 6, 4\n");
    emit_pop_into(emitter, 4);
    emit_pop_into(emitter, 3);

    switch (op) {
        case BINARY_ADD:
        case BINARY_ADD_WRAP:
            fprintf(emitter->output, "    addc 4, 4, 6\n");
            fprintf(emitter->output, "    adde 3, 3, 5\n");
            break;
        case BINARY_SUBTRACT:
        case BINARY_SUBTRACT_WRAP:
            fprintf(emitter->output, "    subfc 4, 6, 4\n");
            fprintf(emitter->output, "    subfe 3, 5, 3\n");
            break;
        case BINARY_MULTIPLY:
        case BINARY_MULTIPLY_WRAP:
            fprintf(emitter->output, "    mullw 7, 4, 6\n");
            fprintf(emitter->output, "    mulhwu 8, 4, 6\n");
            fprintf(emitter->output, "    mullw 9, 3, 6\n");
            fprintf(emitter->output, "    add 8, 8, 9\n");
            fprintf(emitter->output, "    mullw 9, 4, 5\n");
            fprintf(emitter->output, "    add 8, 8, 9\n");
            fprintf(emitter->output, "    mr 3, 8\n");
            fprintf(emitter->output, "    mr 4, 7\n");
            break;
        case BINARY_BITWISE_AND:
            fprintf(emitter->output, "    and 3, 3, 5\n");
            fprintf(emitter->output, "    and 4, 4, 6\n");
            break;
        case BINARY_BITWISE_OR:
            fprintf(emitter->output, "    or 3, 3, 5\n");
            fprintf(emitter->output, "    or 4, 4, 6\n");
            break;
        case BINARY_BITWISE_XOR:
            fprintf(emitter->output, "    xor 3, 3, 5\n");
            fprintf(emitter->output, "    xor 4, 4, 6\n");
            break;
        case BINARY_SHIFT_LEFT: {
            /* Shift amount in r6 (low 6 bits) */
            uint32_t_c89 lbl_big = allocate_label(emitter);
            uint32_t_c89 lbl_done = allocate_label(emitter);
            fprintf(emitter->output, "    andi. 6, 6, 63\n");
            fprintf(emitter->output, "    cmpwi 0, 6, 32\n");
            fprintf(emitter->output, "    bge L_%lu\n", (unsigned long)lbl_big);
            fprintf(emitter->output, "    subfic 7, 6, 32\n");
            fprintf(emitter->output, "    slw 3, 3, 6\n");
            fprintf(emitter->output, "    srw 8, 4, 7\n");
            fprintf(emitter->output, "    or 3, 3, 8\n");
            fprintf(emitter->output, "    slw 4, 4, 6\n");
            fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_done);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_big);
            fprintf(emitter->output, "    addi 6, 6, -32\n");
            fprintf(emitter->output, "    slw 3, 4, 6\n");
            fprintf(emitter->output, "    li 4, 0\n");
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
            break;
        }
        case BINARY_SHIFT_RIGHT: {
            uint32_t_c89 lbl_big = allocate_label(emitter);
            uint32_t_c89 lbl_done = allocate_label(emitter);
            fprintf(emitter->output, "    andi. 6, 6, 63\n");
            fprintf(emitter->output, "    cmpwi 0, 6, 32\n");
            fprintf(emitter->output, "    bge L_%lu\n", (unsigned long)lbl_big);
            fprintf(emitter->output, "    subfic 7, 6, 32\n");
            fprintf(emitter->output, "    srw 4, 4, 6\n");
            fprintf(emitter->output, "    slw 8, 3, 7\n");
            fprintf(emitter->output, "    or 4, 4, 8\n");
            fprintf(emitter->output, "    %s 3, 3, 6\n", is_signed ? "sraw" : "srw");
            fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_done);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_big);
            fprintf(emitter->output, "    addi 6, 6, -32\n");
            fprintf(emitter->output, "    %s 4, 3, 6\n", is_signed ? "sraw" : "srw");
            if (is_signed) {
                fprintf(emitter->output, "    srawi 3, 3, 31\n");
            } else {
                fprintf(emitter->output, "    li 3, 0\n");
            }
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
            break;
        }
        case BINARY_EQUAL:
        case BINARY_NOT_EQUAL: {
            uint32_t_c89 lbl_neq = allocate_label(emitter);
            uint32_t_c89 lbl_done = allocate_label(emitter);
            fprintf(emitter->output, "    cmpw 0, 3, 5\n");
            fprintf(emitter->output, "    bne L_%lu\n", (unsigned long)lbl_neq);
            fprintf(emitter->output, "    cmpw 0, 4, 6\n");
            fprintf(emitter->output, "    bne L_%lu\n", (unsigned long)lbl_neq);
            fprintf(emitter->output, "    li 3, %d\n", (op == BINARY_EQUAL) ? 1 : 0);
            fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_done);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_neq);
            fprintf(emitter->output, "    li 3, %d\n", (op == BINARY_EQUAL) ? 0 : 1);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
            break;
        }
        case BINARY_LESS:
        case BINARY_LESS_EQUAL:
        case BINARY_GREATER:
        case BINARY_GREATER_EQUAL: {
            uint32_t_c89 lbl_true = allocate_label(emitter);
            uint32_t_c89 lbl_false = allocate_label(emitter);
            uint32_t_c89 lbl_done = allocate_label(emitter);
            const char *hi_cmp = is_signed ? "cmpw" : "cmplw";
            const char *strict_yes = (op == BINARY_LESS || op == BINARY_LESS_EQUAL) ? "blt" : "bgt";
            const char *strict_no = (op == BINARY_LESS || op == BINARY_LESS_EQUAL) ? "bgt" : "blt";
            const char *lo_br = "blt";
            if (op == BINARY_LESS) lo_br = "blt";
            else if (op == BINARY_LESS_EQUAL) lo_br = "ble";
            else if (op == BINARY_GREATER) lo_br = "bgt";
            else lo_br = "bge";

            fprintf(emitter->output, "    %s 0, 3, 5\n", hi_cmp);
            fprintf(emitter->output, "    %s L_%lu\n", strict_yes, (unsigned long)lbl_true);
            fprintf(emitter->output, "    %s L_%lu\n", strict_no, (unsigned long)lbl_false);
            fprintf(emitter->output, "    cmplw 0, 4, 6\n");
            fprintf(emitter->output, "    %s L_%lu\n", lo_br, (unsigned long)lbl_true);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_false);
            fprintf(emitter->output, "    li 3, 0\n");
            fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_done);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_true);
            fprintf(emitter->output, "    li 3, 1\n");
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
            break;
        }
        case BINARY_REMAINDER:
            fprintf(emitter->output, "    %s 7, 4, 6\n", is_signed ? "divw" : "divwu");
            fprintf(emitter->output, "    mullw 7, 7, 6\n");
            fprintf(emitter->output, "    subf 4, 7, 4\n");
            if (is_signed) {
                fprintf(emitter->output, "    srawi 3, 4, 31\n");
            } else {
                fprintf(emitter->output, "    li 3, 0\n");
            }
            break;
        default:
            fprintf(emitter->output, "    %s 4, 4, 6\n", is_signed ? "divw" : "divwu");
            if (is_signed) {
                fprintf(emitter->output, "    srawi 3, 4, 31\n");
            } else {
                fprintf(emitter->output, "    li 3, 0\n");
            }
            break;
    }
}

static int expr_allocated_fpr(const Expression *expr) {
    if (expr != NULL && expr->kind == EXPR_IDENTIFIER &&
        expr->data.identifier.resolved_symbol != NULL &&
        expr->data.identifier.resolved_symbol->allocated_fpr >= 14) {
        return (int)expr->data.identifier.resolved_symbol->allocated_fpr;
    }
    return 0;
}

static void emit_binary_float(PowerPcEmitter *emitter, Expression *expr) {
    BinaryOperator op = expr->data.binary.op;
    bool_c89 is_single = type_is_f32(expr->data.binary.left->resolved_type);
    int fl = expr_allocated_fpr(expr->data.binary.left);
    int fr = expr_allocated_fpr(expr->data.binary.right);

    /* PowerPC 604e Fused Multiply-Add: (a * b) +/- c -> fmadd/fmsub */
    if ((op == BINARY_ADD || op == BINARY_SUBTRACT) &&
        expr->data.binary.left->kind == EXPR_BINARY &&
        expr->data.binary.left->data.binary.op == BINARY_MULTIPLY &&
        type_is_float(expr->data.binary.left->resolved_type)) {
        int fa = expr_allocated_fpr(expr->data.binary.left->data.binary.left);
        int fb = expr_allocated_fpr(expr->data.binary.left->data.binary.right);
        int fc = fr;
        if (fa >= 14 && fb >= 14 && fc >= 14) {
            fprintf(emitter->output, "    %s 1, %d, %d, %d\n",
                    (op == BINARY_ADD) ? (is_single ? "fmadds" : "fmadd")
                                       : (is_single ? "fmsubs" : "fmsub"),
                    fa, fb, fc);
            return;
        }
        emit_expression(emitter, expr->data.binary.left->data.binary.left);
        emit_push_f1(emitter);
        emit_expression(emitter, expr->data.binary.left->data.binary.right);
        emit_push_f1(emitter);
        emit_expression(emitter, expr->data.binary.right);
        fprintf(emitter->output, "    fmr 3, 1\n");
        emit_pop_fp_into(emitter, 2);
        emit_pop_fp_into(emitter, 1);
        if (op == BINARY_ADD) {
            fprintf(emitter->output, "    %s 1, 1, 2, 3\n", is_single ? "fmadds" : "fmadd");
        } else {
            fprintf(emitter->output, "    %s 1, 1, 2, 3\n", is_single ? "fmsubs" : "fmsub");
        }
        return;
    }

    if (fl >= 14 && fr >= 14) {
        /* Direct FPR-to-FPR op: zero temp-stack spills */
    } else if (fr >= 14) {
        emit_expression(emitter, expr->data.binary.left);
        fl = 1;
    } else {
        emit_expression(emitter, expr->data.binary.left);
        emit_push_f1(emitter);
        emit_expression(emitter, expr->data.binary.right);
        fprintf(emitter->output, "    fmr 2, 1\n");
        emit_pop_fp_into(emitter, 1);
        fl = 1;
        fr = 2;
    }

    switch (op) {
        case BINARY_ADD:      fprintf(emitter->output, "    %s 1, %d, %d\n", is_single ? "fadds" : "fadd", fl, fr); break;
        case BINARY_SUBTRACT: fprintf(emitter->output, "    %s 1, %d, %d\n", is_single ? "fsubs" : "fsub", fl, fr); break;
        case BINARY_MULTIPLY: fprintf(emitter->output, "    %s 1, %d, %d\n", is_single ? "fmuls" : "fmul", fl, fr); break;
        case BINARY_DIVIDE:   fprintf(emitter->output, "    %s 1, %d, %d\n", is_single ? "fdivs" : "fdiv", fl, fr); break;
        case BINARY_EQUAL:
        case BINARY_NOT_EQUAL:
        case BINARY_LESS:
        case BINARY_LESS_EQUAL:
        case BINARY_GREATER:
        case BINARY_GREATER_EQUAL: {
            const char *br = "beq";
            uint32_t_c89 lbl_done = allocate_label(emitter);
            if (op == BINARY_EQUAL) br = "beq";
            else if (op == BINARY_NOT_EQUAL) br = "bne";
            else if (op == BINARY_LESS) br = "blt";
            else if (op == BINARY_LESS_EQUAL) br = "ble";
            else if (op == BINARY_GREATER) br = "bgt";
            else br = "bge";
            fprintf(emitter->output, "    fcmpu 0, %d, %d\n", fl, fr);
            fprintf(emitter->output, "    li 3, 1\n");
            fprintf(emitter->output, "    %s L_%lu\n", br, (unsigned long)lbl_done);
            fprintf(emitter->output, "    li 3, 0\n");
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
            break;
        }
        default:
            break;
    }
}

/* --------------------------------------------------------------------------
 * Expression emission (result in r3, r3:r4 for 2-word, or f1 for float)
 * -------------------------------------------------------------------------- */

static void emit_builtin_call(PowerPcEmitter *emitter, Expression *expr) {
    StringSlice name = expr->data.builtin_call.builtin_name;
    ExpressionListItem *arg1 = expr->data.builtin_call.first_arg;
    ExpressionListItem *arg2 = (arg1 != NULL) ? arg1->next : NULL;

    if (expr->data.builtin_call.has_const_bool_result) {
        emit_load_immediate(emitter, 3, expr->data.builtin_call.const_bool_result ? 1 : 0);
        return;
    }

    if (expr->data.builtin_call.has_const_int_result) {
        emit_load_immediate(emitter, 3, expr->data.builtin_call.const_int_result);
        return;
    }

    if (string_slice_equals_cstr(name, "@clz") && arg1 != NULL) {
        SemanticType *at = arg1->expression->resolved_type;
        uint32_t_c89 bits = (at != NULL && at->kind == SEM_TYPE_INTEGER) ? at->data.integer.bit_width : 32U;
        emit_expression(emitter, arg1->expression);
        fprintf(emitter->output, "    cntlzw 3, 3\n");
        if (bits < 32U) {
            fprintf(emitter->output, "    addi 3, 3, %ld\n", (long)(-(int32_t_c89)(32U - bits)));
        }
        return;
    }

    if (string_slice_equals_cstr(name, "@ctz") && arg1 != NULL) {
        SemanticType *at = arg1->expression->resolved_type;
        uint32_t_c89 bits = (at != NULL && at->kind == SEM_TYPE_INTEGER) ? at->data.integer.bit_width : 32U;
        uint32_t_c89 lbl_z = allocate_label(emitter);
        uint32_t_c89 lbl_d = allocate_label(emitter);
        emit_expression(emitter, arg1->expression);
        fprintf(emitter->output, "    cmpwi 0, 3, 0\n");
        fprintf(emitter->output, "    beq L_%lu\n", (unsigned long)lbl_z);
        fprintf(emitter->output, "    neg 4, 3\n");
        fprintf(emitter->output, "    and 4, 3, 4\n");
        fprintf(emitter->output, "    cntlzw 4, 4\n");
        fprintf(emitter->output, "    subfic 3, 4, 31\n");
        fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_d);
        fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_z);
        emit_load_immediate(emitter, 3, (int32_t_c89)bits);
        fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_d);
        return;
    }

    if (string_slice_equals_cstr(name, "@popCount") && arg1 != NULL) {
        uint32_t_c89 lbl_lp = allocate_label(emitter);
        uint32_t_c89 lbl_dn = allocate_label(emitter);
        emit_expression(emitter, arg1->expression);
        fprintf(emitter->output, "    li 4, 0\n");
        fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_lp);
        fprintf(emitter->output, "    cmpwi 0, 3, 0\n");
        fprintf(emitter->output, "    beq L_%lu\n", (unsigned long)lbl_dn);
        fprintf(emitter->output, "    addi 5, 3, -1\n");
        fprintf(emitter->output, "    and 3, 3, 5\n");
        fprintf(emitter->output, "    addi 4, 4, 1\n");
        fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_lp);
        fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_dn);
        fprintf(emitter->output, "    mr 3, 4\n");
        return;
    }

    if (string_slice_equals_cstr(name, "@byteSwap") && arg1 != NULL) {
        SemanticType *at = arg1->expression->resolved_type;
        uint32_t_c89 bits = (at != NULL && at->kind == SEM_TYPE_INTEGER) ? at->data.integer.bit_width : 32U;
        emit_expression(emitter, arg1->expression);
        if (bits == 16U) {
            fprintf(emitter->output, "    rlwinm 4, 3, 8, 16, 23\n");
            fprintf(emitter->output, "    rlwinm 5, 3, 24, 24, 31\n");
            fprintf(emitter->output, "    or 3, 4, 5\n");
        } else if (bits == 32U) {
            fprintf(emitter->output, "    rlwinm 4, 3, 8, 24, 31\n");
            fprintf(emitter->output, "    rlwimi 4, 3, 24, 16, 23\n");
            fprintf(emitter->output, "    rlwimi 4, 3, 24, 0, 7\n");
            fprintf(emitter->output, "    rlwimi 4, 3, 8, 8, 15\n");
            fprintf(emitter->output, "    mr 3, 4\n");
        }
        return;
    }

    if (string_slice_equals_cstr(name, "@abs") && arg1 != NULL) {
        emit_expression(emitter, arg1->expression);
        if (type_is_float(expr->resolved_type)) {
            fprintf(emitter->output, "    fabs 1, 1\n");
        } else {
            fprintf(emitter->output, "    srawi 4, 3, 31\n");
            fprintf(emitter->output, "    xor 3, 3, 4\n");
            fprintf(emitter->output, "    subf 3, 4, 3\n");
        }
        return;
    }

    if ((string_slice_equals_cstr(name, "@min") || string_slice_equals_cstr(name, "@max")) &&
        arg1 != NULL && arg2 != NULL) {
        bool_c89 is_min = string_slice_equals_cstr(name, "@min");
        uint32_t_c89 lbl_done = allocate_label(emitter);
        if (type_is_float(expr->resolved_type)) {
            int fa = expr_allocated_fpr(arg1->expression);
            int fb = expr_allocated_fpr(arg2->expression);
            if (fa >= 14 && fb >= 14) {
                fprintf(emitter->output, "    fsub 0, %d, %d\n", fa, fb);
                if (is_min) {
                    fprintf(emitter->output, "    fsel 1, 0, %d, %d\n", fb, fa);
                } else {
                    fprintf(emitter->output, "    fsel 1, 0, %d, %d\n", fa, fb);
                }
            } else if (fb >= 14) {
                emit_expression(emitter, arg1->expression);
                fprintf(emitter->output, "    fsub 0, 1, %d\n", fb);
                if (is_min) {
                    fprintf(emitter->output, "    fsel 1, 0, %d, 1\n", fb);
                } else {
                    fprintf(emitter->output, "    fsel 1, 0, 1, %d\n", fb);
                }
            } else {
                emit_expression(emitter, arg1->expression);
                emit_push_f1(emitter);
                emit_expression(emitter, arg2->expression);
                fprintf(emitter->output, "    fmr 2, 1\n");
                emit_pop_fp_into(emitter, 1);
                /* PowerPC 604e branchless fsel: f0 = a - b; if f0 >= 0 select b (min) or a (max) */
                fprintf(emitter->output, "    fsub 0, 1, 2\n");
                if (is_min) {
                    fprintf(emitter->output, "    fsel 1, 0, 2, 1\n");
                } else {
                    fprintf(emitter->output, "    fsel 1, 0, 1, 2\n");
                }
            }
        } else {
            bool_c89 is_signed = type_is_signed_int(expr->resolved_type);
            emit_expression(emitter, arg1->expression);
            emit_push_r3(emitter);
            emit_expression(emitter, arg2->expression);
            fprintf(emitter->output, "    mr 4, 3\n");
            emit_pop_into(emitter, 3);
            fprintf(emitter->output, "    %s 0, 3, 4\n", is_signed ? "cmpw" : "cmplw");
            fprintf(emitter->output, "    %s L_%lu\n", is_min ? "ble" : "bge", (unsigned long)lbl_done);
            fprintf(emitter->output, "    mr 3, 4\n");
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
        }
        return;
    }

    if ((string_slice_equals_cstr(name, "@shlExact") || string_slice_equals_cstr(name, "@shrExact")) &&
        arg1 != NULL && arg2 != NULL) {
        bool_c89 is_shl = string_slice_equals_cstr(name, "@shlExact");
        bool_c89 is_signed = type_is_signed_int(expr->resolved_type);
        emit_expression(emitter, arg1->expression);
        emit_push_r3(emitter);
        emit_expression(emitter, arg2->expression);
        fprintf(emitter->output, "    mr 4, 3\n");
        emit_pop_into(emitter, 3);
        fprintf(emitter->output, "    %s 3, 3, 4\n", is_shl ? "slw" : (is_signed ? "sraw" : "srw"));
        return;
    }

    if (string_slice_equals_cstr(name, "@reduce") && arg1 != NULL && arg2 != NULL) {
        SemanticType *vt = arg2->expression->resolved_type;
        if (vt != NULL && (vt->kind == SEM_TYPE_VECTOR || vt->kind == SEM_TYPE_ARRAY) &&
            arg1->expression->kind == EXPR_ENUM_LITERAL) {
            StringSlice opname = arg1->expression->data.enum_literal.name;
            uint32_t_c89 len = vt->data.array.length;
            SemanticType *et = vt->data.array.element_type;
            uint32_t_c89 esz = et->size_bytes;
            uint32_t_c89 i;
            emit_lvalue_address(emitter, arg2->expression);
            fprintf(emitter->output, "    mr 11, 3\n");
            emit_load_from_addr_reg(emitter, 3, 11, 0, et);
            for (i = 1U; i < len; i += 1U) {
                emit_load_from_addr_reg(emitter, 4, 11, (int32_t_c89)(i * esz), et);
                if (string_slice_equals_cstr(opname, "Add")) fprintf(emitter->output, "    add 3, 3, 4\n");
                else if (string_slice_equals_cstr(opname, "Mul")) fprintf(emitter->output, "    mullw 3, 3, 4\n");
                else if (string_slice_equals_cstr(opname, "And")) fprintf(emitter->output, "    and 3, 3, 4\n");
                else if (string_slice_equals_cstr(opname, "Or"))  fprintf(emitter->output, "    or 3, 3, 4\n");
                else if (string_slice_equals_cstr(opname, "Xor")) fprintf(emitter->output, "    xor 3, 3, 4\n");
                else if (string_slice_equals_cstr(opname, "Min") || string_slice_equals_cstr(opname, "Max")) {
                    uint32_t_c89 lbl_k = allocate_label(emitter);
                    fprintf(emitter->output, "    cmpw 0, 3, 4\n");
                    fprintf(emitter->output, "    %s L_%lu\n",
                            string_slice_equals_cstr(opname, "Min") ? "ble" : "bge",
                            (unsigned long)lbl_k);
                    fprintf(emitter->output, "    mr 3, 4\n");
                    fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_k);
                }
            }
            return;
        }
    }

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

    if (string_slice_equals_cstr(name, "@intFromFloat")) {
        int32_t_c89 slot_off = emitter->temp_base_offset + emitter->temp_depth * 4;
        if (arg1 != NULL) {
            emit_expression(emitter, arg1->expression);
            fprintf(emitter->output, "    fctiwz 1, 1\n");
            /* PowerPC 604e stfiwx: 4-byte store avoids 8->4 LSU store-forwarding stall */
            emit_load_frame_addr(emitter, 11, slot_off);
            fprintf(emitter->output, "    stfiwx 1, 0, 11\n");
            emit_fp_load_word(emitter, 3, slot_off);
            if (type_is_64_int(expr->resolved_type)) {
                fprintf(emitter->output, "    mr 4, 3\n");
                fprintf(emitter->output, "    srawi 3, 4, 31\n");
            }
        }
        return;
    }

    if (string_slice_equals_cstr(name, "@floatFromInt")) {
        int32_t_c89 slot_off = emitter->temp_base_offset + emitter->temp_depth * 4;
        emitter->uses_i2f_bias = BOOL_TRUE;
        if (arg1 != NULL) {
            emit_expression(emitter, arg1->expression);
            if (type_is_64_int(arg1->expression->resolved_type)) {
                fprintf(emitter->output, "    mr 3, 4\n");
            }
            fprintf(emitter->output, "    lis 4, 17200\n"); /* 0x4330 */
            fprintf(emitter->output, "    stw 4, %ld(31)\n", (long)slot_off);
            fprintf(emitter->output, "    xoris 3, 3, 32768\n"); /* 0x8000 */
            fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)(slot_off + 4));
            fprintf(emitter->output, "    lfd 1, %ld(31)\n", (long)slot_off);
            fprintf(emitter->output, "    lwz 11, T_i2f_bias(2)\n");
            fprintf(emitter->output, "    lfd 2, 0(11)\n");
            fprintf(emitter->output, "    fsub 1, 1, 2\n");
            if (type_is_f32(expr->resolved_type)) {
                fprintf(emitter->output, "    frsp 1, 1\n");
            }
        }
        return;
    }

    if (string_slice_equals_cstr(name, "@floatCast")) {
        if (arg1 != NULL) {
            emit_expression(emitter, arg1->expression);
            if (type_is_f32(expr->resolved_type)) {
                fprintf(emitter->output, "    frsp 1, 1\n");
            }
        }
        return;
    }

    if (string_slice_equals_cstr(name, "@as") ||
        string_slice_equals_cstr(name, "@intCast") ||
        string_slice_equals_cstr(name, "@truncate") ||
        string_slice_equals_cstr(name, "@bitCast") ||
        string_slice_equals_cstr(name, "@ptrCast") ||
        string_slice_equals_cstr(name, "@alignCast") ||
        string_slice_equals_cstr(name, "@intFromPtr") ||
        string_slice_equals_cstr(name, "@ptrFromInt") ||
        string_slice_equals_cstr(name, "@backingInt") ||
        string_slice_equals_cstr(name, "@fromBackingInt")) {
        if (arg1 != NULL) {
            emit_expression_as_type(emitter, arg1->expression, expr->resolved_type);
            emit_mask_narrow_int(emitter, expr->resolved_type);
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

static void emit_saturating_op(PowerPcEmitter *emitter,
                               BinaryOperator op,
                               const SemanticType *type) {
    uint32_t_c89 bits = (type != NULL && type->kind == SEM_TYPE_INTEGER)
                            ? type->data.integer.bit_width
                            : 32U;
    bool_c89 is_signed = type_is_signed_int(type);
    uint32_t_c89 lbl_done = allocate_label(emitter);
    uint32_t_c89 lbl_hi = allocate_label(emitter);
    uint32_t_c89 lbl_lo = allocate_label(emitter);

    if (!is_signed) {
        uint32_t_c89 max_val = (bits >= 32U) ? 0xFFFFFFFFU : ((1U << bits) - 1U);
        if (op == BINARY_ADD_SAT) {
            fprintf(emitter->output, "    add 5, 3, 4\n");
            if (bits < 32U) {
                emit_load_immediate(emitter, 6, (int32_t_c89)max_val);
                fprintf(emitter->output, "    cmplw 0, 5, 6\n");
                fprintf(emitter->output, "    bgt L_%lu\n", (unsigned long)lbl_hi);
                fprintf(emitter->output, "    mr 3, 5\n");
                fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_done);
            } else {
                fprintf(emitter->output, "    cmplw 0, 5, 3\n");
                fprintf(emitter->output, "    blt L_%lu\n", (unsigned long)lbl_hi);
                fprintf(emitter->output, "    mr 3, 5\n");
                fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_done);
            }
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_hi);
            emit_load_immediate(emitter, 3, (int32_t_c89)max_val);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
        } else if (op == BINARY_SUBTRACT_SAT) {
            fprintf(emitter->output, "    cmplw 0, 3, 4\n");
            fprintf(emitter->output, "    blt L_%lu\n", (unsigned long)lbl_lo);
            fprintf(emitter->output, "    subf 3, 4, 3\n");
            fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_done);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_lo);
            fprintf(emitter->output, "    li 3, 0\n");
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
        } else if (op == BINARY_MULTIPLY_SAT) {
            fprintf(emitter->output, "    mulhwu 6, 3, 4\n");
            fprintf(emitter->output, "    mullw 5, 3, 4\n");
            fprintf(emitter->output, "    cmpwi 0, 6, 0\n");
            fprintf(emitter->output, "    bne L_%lu\n", (unsigned long)lbl_hi);
            if (bits < 32U) {
                emit_load_immediate(emitter, 6, (int32_t_c89)max_val);
                fprintf(emitter->output, "    cmplw 0, 5, 6\n");
                fprintf(emitter->output, "    bgt L_%lu\n", (unsigned long)lbl_hi);
            }
            fprintf(emitter->output, "    mr 3, 5\n");
            fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_done);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_hi);
            emit_load_immediate(emitter, 3, (int32_t_c89)max_val);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
        } else {
            /* BINARY_SHIFT_LEFT_SAT */
            fprintf(emitter->output, "    slw 5, 3, 4\n");
            fprintf(emitter->output, "    srw 6, 5, 4\n");
            fprintf(emitter->output, "    cmplw 0, 6, 3\n");
            fprintf(emitter->output, "    bne L_%lu\n", (unsigned long)lbl_hi);
            if (bits < 32U) {
                emit_load_immediate(emitter, 6, (int32_t_c89)max_val);
                fprintf(emitter->output, "    cmplw 0, 5, 6\n");
                fprintf(emitter->output, "    bgt L_%lu\n", (unsigned long)lbl_hi);
            }
            fprintf(emitter->output, "    mr 3, 5\n");
            fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_done);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_hi);
            emit_load_immediate(emitter, 3, (int32_t_c89)max_val);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
        }
    } else {
        int32_t_c89 max_val = (bits >= 32U) ? 2147483647 : (int32_t_c89)((1U << (bits - 1U)) - 1U);
        int32_t_c89 min_val = (bits >= 32U) ? (-2147483647 - 1) : (-(int32_t_c89)(1U << (bits - 1U)));

        if (op == BINARY_ADD_SAT) {
            fprintf(emitter->output, "    add 5, 3, 4\n");
        } else if (op == BINARY_SUBTRACT_SAT) {
            fprintf(emitter->output, "    subf 5, 4, 3\n");
        } else if (op == BINARY_MULTIPLY_SAT) {
            fprintf(emitter->output, "    mullw 5, 3, 4\n");
        } else {
            fprintf(emitter->output, "    slw 5, 3, 4\n");
        }
        if (bits < 32U) {
            emit_load_immediate(emitter, 6, max_val);
            fprintf(emitter->output, "    cmpw 0, 5, 6\n");
            fprintf(emitter->output, "    bgt L_%lu\n", (unsigned long)lbl_hi);
            emit_load_immediate(emitter, 6, min_val);
            fprintf(emitter->output, "    cmpw 0, 5, 6\n");
            fprintf(emitter->output, "    blt L_%lu\n", (unsigned long)lbl_lo);
            fprintf(emitter->output, "    mr 3, 5\n");
            fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_done);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_hi);
            emit_load_immediate(emitter, 3, max_val);
            fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_done);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_lo);
            emit_load_immediate(emitter, 3, min_val);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
        } else {
            /* 32-bit signed add/sub overflow detection via sign bits */
            if (op == BINARY_ADD_SAT) {
                fprintf(emitter->output, "    xor 6, 3, 5\n");
                fprintf(emitter->output, "    xor 7, 4, 5\n");
                fprintf(emitter->output, "    and. 6, 6, 7\n");
                fprintf(emitter->output, "    bge L_%lu\n", (unsigned long)lbl_done);
                fprintf(emitter->output, "    cmpwi 0, 3, 0\n");
                fprintf(emitter->output, "    blt L_%lu\n", (unsigned long)lbl_lo);
                emit_load_immediate(emitter, 5, max_val);
                fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_done);
                fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_lo);
                emit_load_immediate(emitter, 5, min_val);
                fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
                fprintf(emitter->output, "    mr 3, 5\n");
            } else {
                fprintf(emitter->output, "    mr 3, 5\n");
            }
        }
    }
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
    int32_t_c89 union_addr_slot = 0;
    SemanticType *subj_type = expr->data.switch_expr.subject->resolved_type;
    bool_c89 is_tagged_union = (subj_type != NULL && subj_type->kind == SEM_TYPE_UNION &&
                                subj_type->data.union_type.is_tagged);

    for (prong = expr->data.switch_expr.first_prong; prong != NULL; prong = prong->next) {
        prong_count += 1U;
    }
    prong_labels = (uint32_t_c89 *)memory_arena_allocate(emitter->arena,
                                                         (prong_count + 1U) * sizeof(uint32_t_c89));
    for (idx = 0U; idx < prong_count; idx += 1U) {
        prong_labels[idx] = allocate_label(emitter);
    }

    if (is_tagged_union) {
        emit_lvalue_address(emitter, expr->data.switch_expr.subject);
        union_addr_slot = emitter->temp_base_offset + emitter->temp_depth * 4;
        emit_push_r3(emitter);
        fprintf(emitter->output, "    lwz 3, 0(3)\n"); /* tag word */
    } else {
        emit_expression(emitter, expr->data.switch_expr.subject);
    }
    subj_slot_offset = emitter->temp_base_offset + emitter->temp_depth * 4;
    emit_push_r3(emitter);

    /* Dispatch */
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

    /* Prong bodies */
    idx = 0U;
    for (prong = expr->data.switch_expr.first_prong; prong != NULL; prong = prong->next, idx += 1U) {
        fprintf(emitter->output, "L_%lu:\n", (unsigned long)prong_labels[idx]);
        if (prong->has_capture && prong->capture_symbol != NULL && is_tagged_union) {
            int32_t_c89 coff = AIX_LOCAL_BASE_OFFSET + prong->capture_symbol->stack_offset;
            uint32_t_c89 poff = subj_type->data.union_type.payload_offset;
            fprintf(emitter->output, "    lwz 11, %ld(31)\n", (long)union_addr_slot);
            if (prong->capture_is_ptr) {
                fprintf(emitter->output, "    addi 3, 11, %lu\n", (unsigned long)poff);
                fprintf(emitter->output, "    stw 3, %ld(31)\n", (long)coff);
            } else if (prong->capture_symbol->type->kind != SEM_TYPE_VOID) {
                emit_load_from_addr_reg(emitter, 3, 11, (int32_t_c89)poff, prong->capture_symbol->type);
                emit_store_to_addr_reg(emitter, 3, 31, coff, prong->capture_symbol->type);
            }
        }
        if (prong->result_stmt != NULL) {
            emit_statement(emitter, prong->result_stmt);
        } else if (prong->result_expr != NULL) {
            emit_expression_as_type(emitter, prong->result_expr, expr->resolved_type);
        }
        fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_end);
    }

    fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_end);
    emitter->temp_depth -= (is_tagged_union ? 2 : 1);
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

    fprintf(emitter->output, "    lwz 5, %ld(31)\n", (long)start_slot);
    fprintf(emitter->output, "    subf 4, 5, 3\n");

    if (elem_size != 1U) {
        emit_load_immediate(emitter, 6, (int32_t_c89)elem_size);
        fprintf(emitter->output, "    mullw 5, 5, 6\n");
    }
    fprintf(emitter->output, "    lwz 3, %ld(31)\n", (long)ptr_slot);
    fprintf(emitter->output, "    add 3, 3, 5\n");

    emitter->temp_depth -= 3;
}

typedef struct CallArgSlot {
    bool_c89 is_float;
    uint32_t_c89 reg_index;
    int32_t_c89 temp_offset;
} CallArgSlot;

static void emit_call(PowerPcEmitter *emitter, Expression *expr) {
    SemanticType *fn_type = NULL;
    SemanticParamType *param = NULL;
    ExpressionListItem *arg;
    CallArgSlot slots[32];
    uint32_t_c89 slot_count = 0U;
    uint32_t_c89 gpr_idx = 0U;
    uint32_t_c89 fpr_idx = 0U;
    uint32_t_c89 arg_idx = 0U;
    int32_t_c89 saved_temp_depth = emitter->temp_depth;
    uint32_t_c89 s;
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

    /* Hidden sret pointer in r3 when calling a function returning struct/union/array */
    if (fn_type != NULL && type_uses_sret(fn_type->data.function.return_type)) {
        int32_t_c89 toff = emitter->temp_base_offset + emitter->temp_depth * 4;
        int32_t_c89 dst_frame_off = emitter->pending_call_sret_frame_offset;
        if (dst_frame_off < 0) {
            /* Allocate temporary space on temp stack for discarded/intermediate sret */
            uint32_t_c89 words = (fn_type->data.function.return_type->size_bytes + 3U) / 4U;
            if (words < 1U) words = 1U;
            dst_frame_off = emitter->temp_base_offset + emitter->temp_depth * 4;
            emitter->temp_depth += (int32_t_c89)words;
            toff = emitter->temp_base_offset + emitter->temp_depth * 4;
        }
        fprintf(emitter->output, "    addi 3, 31, %ld\n", (long)dst_frame_off);
        emit_push_reg(emitter, 3);
        slots[slot_count].is_float = BOOL_FALSE;
        slots[slot_count].reg_index = gpr_idx++;
        slots[slot_count].temp_offset = toff;
        slot_count += 1U;
    }

    if (expr->data.call.is_method_call) {
        int32_t_c89 toff = emitter->temp_base_offset + emitter->temp_depth * 4;
        if (expr->data.call.receiver_needs_address) {
            emit_lvalue_address(emitter, expr->data.call.method_receiver);
        } else {
            emit_expression(emitter, expr->data.call.method_receiver);
        }
        emit_push_reg(emitter, 3);
        slots[slot_count].is_float = BOOL_FALSE;
        slots[slot_count].reg_index = gpr_idx++;
        slots[slot_count].temp_offset = toff;
        slot_count += 1U;
        if (param != NULL) {
            param = param->next;
        }
    }

    for (arg = expr->data.call.first_arg; arg != NULL; arg = arg->next, arg_idx += 1U) {
        SemanticType *ptype;
        if ((expr->data.call.comptime_arg_mask & (1U << arg_idx)) != 0U) {
            continue;
        }
        ptype = (param != NULL) ? param->param_type : arg->expression->resolved_type;

        if (type_is_multiword_aggregate(ptype)) {
            uint32_t_c89 nwords = (ptype->size_bytes + 3U) / 4U;
            uint32_t_c89 w;
            int32_t_c89 src_base = -1;
            if (arg->expression->kind == EXPR_STRUCT_INITIALIZER ||
                arg->expression->kind == EXPR_ARRAY_INITIALIZER ||
                arg->expression->kind == EXPR_CALL) {
                src_base = emitter->temp_base_offset + emitter->temp_depth * 4;
                emitter->temp_depth += (int32_t_c89)nwords;
                emit_initializer_into_addr(emitter, arg->expression, src_base, ptype);
                emit_fp_addr(emitter, 11, src_base);
            } else {
                emit_lvalue_address(emitter, arg->expression);
                fprintf(emitter->output, "    mr 11, 3\n");
            }
            for (w = 0U; w < nwords && slot_count < 32U; w += 1U) {
                int32_t_c89 toffw = emitter->temp_base_offset + emitter->temp_depth * 4;
                fprintf(emitter->output, "    lwz 3, %lu(11)\n", (unsigned long)(w * 4U));
                emit_push_reg(emitter, 3);
                slots[slot_count].is_float = BOOL_FALSE;
                slots[slot_count].reg_index = gpr_idx++;
                slots[slot_count].temp_offset = toffw;
                slot_count += 1U;
            }
            if (param != NULL) {
                param = param->next;
            }
            continue;
        }

        emit_expression_as_type(emitter, arg->expression, ptype);

        if (type_is_float(ptype)) {
            int32_t_c89 toff = emitter->temp_base_offset + emitter->temp_depth * 4;
            emit_push_f1(emitter);
            slots[slot_count].is_float = BOOL_TRUE;
            slots[slot_count].reg_index = fpr_idx++;
            slots[slot_count].temp_offset = toff;
            slot_count += 1U;
            gpr_idx += type_is_f32(ptype) ? 1U : 2U;
        } else {
            int32_t_c89 toff0 = emitter->temp_base_offset + emitter->temp_depth * 4;
            emit_push_reg(emitter, 3);
            slots[slot_count].is_float = BOOL_FALSE;
            slots[slot_count].reg_index = gpr_idx++;
            slots[slot_count].temp_offset = toff0;
            slot_count += 1U;
            if (type_is_two_word(ptype)) {
                int32_t_c89 toff1 = emitter->temp_base_offset + emitter->temp_depth * 4;
                emit_push_reg(emitter, 4);
                slots[slot_count].is_float = BOOL_FALSE;
                slots[slot_count].reg_index = gpr_idx++;
                slots[slot_count].temp_offset = toff1;
                slot_count += 1U;
            }
        }
        if (param != NULL) {
            param = param->next;
        }
    }

    if (is_indirect) {
        emit_expression(emitter, expr->data.call.callee);
        fprintf(emitter->output, "    mr 12, 3\n");
    }

    /* Load all evaluated arguments into r3..r10, stack 56(1)+, and f1..f13 */
    for (s = 0U; s < slot_count; s += 1U) {
        if (slots[s].is_float) {
            if (slots[s].temp_offset >= -32768 && slots[s].temp_offset <= 32767) {
                fprintf(emitter->output, "    lfd %u, %ld(31)\n",
                        (unsigned int)(1U + slots[s].reg_index),
                        (long)slots[s].temp_offset);
            } else {
                emit_load_immediate(emitter, 11, slots[s].temp_offset);
                fprintf(emitter->output, "    add 11, 31, 11\n");
                fprintf(emitter->output, "    lfd %u, 0(11)\n",
                        (unsigned int)(1U + slots[s].reg_index));
            }
        } else if (slots[s].reg_index >= 8U) {
            int32_t_c89 stack_disp = AIX_CALLER_STACK_ARG_OFFSET + (int32_t_c89)((slots[s].reg_index - 8U) * 4U);
            emit_fp_load_word(emitter, 0, slots[s].temp_offset);
            fprintf(emitter->output, "    stw 0, %ld(1)\n", (long)stack_disp);
        } else {
            emit_fp_load_word(emitter, (int)(3U + slots[s].reg_index), slots[s].temp_offset);
        }
    }

    emitter->temp_depth = saved_temp_depth;

    if (!is_indirect) {
        fprintf(emitter->output, "    bl .%.*s\n", (int)direct_name.length, direct_name.data);
        fprintf(emitter->output, "    nop\n");
    } else {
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
            if (type_is_64_int(expr->resolved_type)) {
                emit_load_immediate(emitter, 3, (int32_t_c89)expr->data.integer_literal.value_hi);
                emit_load_immediate(emitter, 4, (int32_t_c89)expr->data.integer_literal.value_lo);
            } else {
                emit_load_immediate(emitter, 3, (int32_t_c89)expr->data.integer_literal.value_lo);
            }
            break;

        case EXPR_FLOAT_LITERAL: {
            bool_c89 is_f32 = (type_is_f32(expr->resolved_type) || type_is_f16(expr->resolved_type))
                                  ? BOOL_TRUE : BOOL_FALSE;
            uint32_t_c89 flt_id = intern_float_literal(emitter, expr->data.float_literal.value, is_f32);
            fprintf(emitter->output, "    lwz 11, T_flt_%lu(2)\n", (unsigned long)flt_id);
            fprintf(emitter->output, "    %s 1, 0(11)\n", is_f32 ? "lfs" : "lfd");
            break;
        }

        case EXPR_CHARACTER_LITERAL:
            emit_load_immediate(emitter, 3, (int32_t_c89)expr->data.character_literal.value);
            break;

        case EXPR_BOOLEAN_LITERAL:
            emit_load_immediate(emitter, 3, expr->data.boolean_literal.value ? 1 : 0);
            break;

        case EXPR_UNDEFINED_LITERAL:
        case EXPR_TYPE_LITERAL:
            emit_load_immediate(emitter, 3, 0);
            break;

        case EXPR_NULL_LITERAL:
            emit_load_immediate(emitter, 3, 0);
            emit_load_immediate(emitter, 4, 0);
            break;

        case EXPR_UNREACHABLE:
            fprintf(emitter->output, "    tw 31, 0, 0\n");
            break;

        case EXPR_ERROR_VALUE:
            emit_load_immediate(emitter, 3, (int32_t_c89)expr->data.error_value.resolved_error_code);
            break;

        case EXPR_STRING_LITERAL: {
            uint32_t_c89 str_id = intern_string_literal(emitter,
                                                        expr->data.string_literal.bytes,
                                                        expr->data.string_literal.length);
            fprintf(emitter->output, "    lwz 3, T_str_%lu(2)\n", (unsigned long)str_id);
            if (expr->resolved_type != NULL && expr->resolved_type->kind == SEM_TYPE_SLICE) {
                emit_load_immediate(emitter, 4, (int32_t_c89)expr->data.string_literal.length);
            }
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
            } else if (sym->has_const_int_value && !type_is_64_int(sym->type)) {
                emit_load_immediate(emitter, 3, sym->const_int_value);
            } else if (sym->kind == SYMBOL_LOCAL_VARIABLE || sym->kind == SYMBOL_PARAMETER) {
                if (sym->allocated_reg2 >= 15) {
                    fprintf(emitter->output, "    mr 3, %d\n", (int)sym->allocated_reg);
                    fprintf(emitter->output, "    mr 4, %d\n", (int)sym->allocated_reg2);
                } else if (sym->allocated_reg >= 14) {
                    fprintf(emitter->output, "    mr 3, %d\n", (int)sym->allocated_reg);
                } else if (sym->allocated_fpr >= 14) {
                    fprintf(emitter->output, "    fmr 1, %d\n", (int)sym->allocated_fpr);
                } else {
                    int32_t_c89 offset = AIX_LOCAL_BASE_OFFSET + sym->stack_offset;
                    emit_load_from_addr_reg(emitter, 3, 31, offset, sym->type);
                }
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
                if (type_is_float(expr->resolved_type) && expr->data.unary.op == UNARY_NEGATE) {
                    fprintf(emitter->output, "    fneg 1, 1\n");
                } else if (type_is_64_int(expr->resolved_type)) {
                    if (expr->data.unary.op == UNARY_NEGATE || expr->data.unary.op == UNARY_NEGATE_WRAP) {
                        fprintf(emitter->output, "    subfic 4, 4, 0\n");
                        fprintf(emitter->output, "    subfze 3, 3\n");
                    } else if (expr->data.unary.op == UNARY_BITWISE_NOT) {
                        fprintf(emitter->output, "    nor 3, 3, 3\n");
                        fprintf(emitter->output, "    nor 4, 4, 4\n");
                    }
                } else {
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

            if ((op == BINARY_EQUAL || op == BINARY_NOT_EQUAL) &&
                expr->data.binary.left->resolved_type != NULL &&
                expr->data.binary.left->resolved_type->kind == SEM_TYPE_OPTIONAL &&
                expr->data.binary.right->kind == EXPR_NULL_LITERAL) {
                bool_c89 is_ptr_opt = expr->data.binary.left->resolved_type->data.optional_type.is_null_pointer_opt;
                bool_c89 is_three = type_is_three_word(expr->data.binary.left->resolved_type);
                emit_expression(emitter, expr->data.binary.left);
                if (!is_ptr_opt) {
                    fprintf(emitter->output, "    mr 3, %d\n", is_three ? 5 : 4);
                }
                emit_load_immediate(emitter, 4, 0);
                emit_comparison(emitter, op, BOOL_FALSE);
                break;
            }

            if (type_is_float(expr->data.binary.left->resolved_type)) {
                emit_binary_float(emitter, expr);
                break;
            }

            if (type_is_64_int(expr->data.binary.left->resolved_type) ||
                type_is_64_int(expr->data.binary.right->resolved_type)) {
                emit_binary_64(emitter, expr);
                break;
            }

            {
                bool_c89 is_signed = type_is_signed_int(expr->data.binary.left->resolved_type);
                int reg_l = 0;
                int reg_r = 0;
                if (expr->data.binary.left->kind == EXPR_IDENTIFIER &&
                    expr->data.binary.left->data.identifier.resolved_symbol != NULL &&
                    expr->data.binary.left->data.identifier.resolved_symbol->allocated_reg >= 14 &&
                    expr->data.binary.left->data.identifier.resolved_symbol->allocated_reg2 == 0) {
                    reg_l = (int)expr->data.binary.left->data.identifier.resolved_symbol->allocated_reg;
                }
                if (expr->data.binary.right->kind == EXPR_IDENTIFIER &&
                    expr->data.binary.right->data.identifier.resolved_symbol != NULL &&
                    expr->data.binary.right->data.identifier.resolved_symbol->allocated_reg >= 14 &&
                    expr->data.binary.right->data.identifier.resolved_symbol->allocated_reg2 == 0) {
                    reg_r = (int)expr->data.binary.right->data.identifier.resolved_symbol->allocated_reg;
                }

                /* PowerPC 604e fast path: direct reg-reg ops without temp spills */
                if (reg_l >= 14 && reg_r >= 14) {
                    if (op == BINARY_ADD) {
                        fprintf(emitter->output, "    add 3, %d, %d\n", reg_l, reg_r);
                        break;
                    }
                    if (op == BINARY_SUBTRACT) {
                        fprintf(emitter->output, "    subf 3, %d, %d\n", reg_r, reg_l);
                        break;
                    }
                    if (op == BINARY_MULTIPLY) {
                        fprintf(emitter->output, "    mullw 3, %d, %d\n", reg_l, reg_r);
                        break;
                    }
                    if (op == BINARY_BITWISE_AND) {
                        fprintf(emitter->output, "    and 3, %d, %d\n", reg_l, reg_r);
                        break;
                    }
                    if (op == BINARY_BITWISE_OR) {
                        fprintf(emitter->output, "    or 3, %d, %d\n", reg_l, reg_r);
                        break;
                    }
                    if (op == BINARY_BITWISE_XOR) {
                        fprintf(emitter->output, "    xor 3, %d, %d\n", reg_l, reg_r);
                        break;
                    }
                    if (op == BINARY_SHIFT_LEFT) {
                        fprintf(emitter->output, "    slw 3, %d, %d\n", reg_l, reg_r);
                        break;
                    }
                    if (op == BINARY_SHIFT_RIGHT) {
                        fprintf(emitter->output, "    %s 3, %d, %d\n", is_signed ? "sraw" : "srw", reg_l, reg_r);
                        break;
                    }
                    if (op == BINARY_EQUAL || op == BINARY_NOT_EQUAL ||
                        op == BINARY_LESS || op == BINARY_LESS_EQUAL ||
                        op == BINARY_GREATER || op == BINARY_GREATER_EQUAL) {
                        uint32_t_c89 lbl_done = allocate_label(emitter);
                        const char *br = "beq";
                        if (op == BINARY_EQUAL) br = "beq";
                        else if (op == BINARY_NOT_EQUAL) br = "bne";
                        else if (op == BINARY_LESS) br = "blt";
                        else if (op == BINARY_LESS_EQUAL) br = "ble";
                        else if (op == BINARY_GREATER) br = "bgt";
                        else if (op == BINARY_GREATER_EQUAL) br = "bge";
                        fprintf(emitter->output, "    %s 0, %d, %d\n", is_signed ? "cmpw" : "cmplw", reg_l, reg_r);
                        fprintf(emitter->output, "    li 3, 1\n");
                        fprintf(emitter->output, "    %s L_%lu\n", br, (unsigned long)lbl_done);
                        fprintf(emitter->output, "    li 3, 0\n");
                        fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
                        break;
                    }
                }

                /* PowerPC 604e fast path: direct reg-imm ops without temp spills */
                if (reg_l >= 14 && expr->data.binary.right->kind == EXPR_INTEGER_LITERAL &&
                    !expr->data.binary.right->data.integer_literal.is_negative &&
                    expr->data.binary.right->data.integer_literal.value_lo <= 32767U) {
                    long imm = (long)expr->data.binary.right->data.integer_literal.value_lo;
                    if (op == BINARY_ADD) {
                        fprintf(emitter->output, "    addi 3, %d, %ld\n", reg_l, imm);
                        break;
                    }
                    if (op == BINARY_SUBTRACT) {
                        fprintf(emitter->output, "    addi 3, %d, %ld\n", reg_l, -imm);
                        break;
                    }
                    if (op == BINARY_BITWISE_AND) {
                        fprintf(emitter->output, "    andi. 3, %d, %ld\n", reg_l, imm);
                        break;
                    }
                    if (op == BINARY_BITWISE_OR) {
                        fprintf(emitter->output, "    ori 3, %d, %ld\n", reg_l, imm);
                        break;
                    }
                    if (op == BINARY_BITWISE_XOR) {
                        fprintf(emitter->output, "    xori 3, %d, %ld\n", reg_l, imm);
                        break;
                    }
                    if (op == BINARY_EQUAL || op == BINARY_NOT_EQUAL ||
                        op == BINARY_LESS || op == BINARY_LESS_EQUAL ||
                        op == BINARY_GREATER || op == BINARY_GREATER_EQUAL) {
                        uint32_t_c89 lbl_done = allocate_label(emitter);
                        const char *br = "beq";
                        if (op == BINARY_EQUAL) br = "beq";
                        else if (op == BINARY_NOT_EQUAL) br = "bne";
                        else if (op == BINARY_LESS) br = "blt";
                        else if (op == BINARY_LESS_EQUAL) br = "ble";
                        else if (op == BINARY_GREATER) br = "bgt";
                        else if (op == BINARY_GREATER_EQUAL) br = "bge";
                        fprintf(emitter->output, "    %s 0, %d, %ld\n", is_signed ? "cmpwi" : "cmplwi", reg_l, imm);
                        fprintf(emitter->output, "    li 3, 1\n");
                        fprintf(emitter->output, "    %s L_%lu\n", br, (unsigned long)lbl_done);
                        fprintf(emitter->output, "    li 3, 0\n");
                        fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
                        break;
                    }
                }

                if (reg_r >= 14) {
                    emit_expression(emitter, expr->data.binary.left);
                    fprintf(emitter->output, "    mr 4, %d\n", reg_r);
                } else if (reg_l >= 14 &&
                           (op == BINARY_ADD || op == BINARY_SUBTRACT || op == BINARY_MULTIPLY ||
                            op == BINARY_BITWISE_AND || op == BINARY_BITWISE_OR || op == BINARY_BITWISE_XOR ||
                            op == BINARY_SHIFT_LEFT || op == BINARY_SHIFT_RIGHT ||
                            op == BINARY_EQUAL || op == BINARY_NOT_EQUAL ||
                            op == BINARY_LESS || op == BINARY_LESS_EQUAL ||
                            op == BINARY_GREATER || op == BINARY_GREATER_EQUAL)) {
                    /* Left is callee-saved GPR: evaluate right into r3 with zero temp-stack spill */
                    emit_expression(emitter, expr->data.binary.right);
                    if (op == BINARY_ADD) {
                        fprintf(emitter->output, "    add 3, %d, 3\n", reg_l);
                        break;
                    }
                    if (op == BINARY_SUBTRACT) {
                        fprintf(emitter->output, "    subf 3, 3, %d\n", reg_l);
                        break;
                    }
                    if (op == BINARY_MULTIPLY) {
                        fprintf(emitter->output, "    mullw 3, %d, 3\n", reg_l);
                        break;
                    }
                    if (op == BINARY_BITWISE_AND) {
                        fprintf(emitter->output, "    and 3, %d, 3\n", reg_l);
                        break;
                    }
                    if (op == BINARY_BITWISE_OR) {
                        fprintf(emitter->output, "    or 3, %d, 3\n", reg_l);
                        break;
                    }
                    if (op == BINARY_BITWISE_XOR) {
                        fprintf(emitter->output, "    xor 3, %d, 3\n", reg_l);
                        break;
                    }
                    if (op == BINARY_SHIFT_LEFT) {
                        fprintf(emitter->output, "    slw 3, %d, 3\n", reg_l);
                        break;
                    }
                    if (op == BINARY_SHIFT_RIGHT) {
                        fprintf(emitter->output, "    %s 3, %d, 3\n", is_signed ? "sraw" : "srw", reg_l);
                        break;
                    }
                    {
                        uint32_t_c89 lbl_done = allocate_label(emitter);
                        const char *br = "beq";
                        if (op == BINARY_EQUAL) br = "beq";
                        else if (op == BINARY_NOT_EQUAL) br = "bne";
                        else if (op == BINARY_LESS) br = "blt";
                        else if (op == BINARY_LESS_EQUAL) br = "ble";
                        else if (op == BINARY_GREATER) br = "bgt";
                        else if (op == BINARY_GREATER_EQUAL) br = "bge";
                        fprintf(emitter->output, "    %s 0, %d, 3\n", is_signed ? "cmpw" : "cmplw", reg_l);
                        fprintf(emitter->output, "    li 3, 1\n");
                        fprintf(emitter->output, "    %s L_%lu\n", br, (unsigned long)lbl_done);
                        fprintf(emitter->output, "    li 3, 0\n");
                        fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
                        break;
                    }
                } else if (expr->data.binary.right->kind == EXPR_INTEGER_LITERAL &&
                           !expr->data.binary.right->data.integer_literal.is_negative &&
                           expr->data.binary.right->data.integer_literal.value_lo <= 32767U) {
                    emit_expression(emitter, expr->data.binary.left);
                    fprintf(emitter->output, "    li 4, %lu\n",
                            (unsigned long)expr->data.binary.right->data.integer_literal.value_lo);
                } else {
                    emit_expression(emitter, expr->data.binary.left);
                    emit_push_r3(emitter);
                    emit_expression(emitter, expr->data.binary.right);
                    fprintf(emitter->output, "    mr 4, 3\n");
                    emit_pop_into(emitter, 3);
                }

                switch (op) {
                    case BINARY_ADD:
                        fprintf(emitter->output, "    add 3, 3, 4\n");
                        break;
                    case BINARY_ADD_WRAP:
                        fprintf(emitter->output, "    add 3, 3, 4\n");
                        emit_mask_narrow_int(emitter, expr->resolved_type);
                        break;
                    case BINARY_ADD_SAT:
                    case BINARY_SUBTRACT_SAT:
                    case BINARY_MULTIPLY_SAT:
                    case BINARY_SHIFT_LEFT_SAT:
                        emit_saturating_op(emitter, op, expr->resolved_type);
                        break;
                    case BINARY_SUBTRACT:
                        fprintf(emitter->output, "    subf 3, 4, 3\n");
                        break;
                    case BINARY_SUBTRACT_WRAP:
                        fprintf(emitter->output, "    subf 3, 4, 3\n");
                        emit_mask_narrow_int(emitter, expr->resolved_type);
                        break;
                    case BINARY_MULTIPLY:
                        fprintf(emitter->output, "    mullw 3, 3, 4\n");
                        break;
                    case BINARY_MULTIPLY_WRAP:
                        fprintf(emitter->output, "    mullw 3, 3, 4\n");
                        emit_mask_narrow_int(emitter, expr->resolved_type);
                        break;
                    case BINARY_DIVIDE: {
                        if (!emitter->strip_safety_checks) {
                            uint32_t_c89 lbl_div_ok = allocate_label(emitter);
                            fprintf(emitter->output, "    cmpwi 0, 4, 0\n");
                            fprintf(emitter->output, "    bne L_%lu\n", (unsigned long)lbl_div_ok);
                            fprintf(emitter->output, "    tw 31, 0, 0\n");
                            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_div_ok);
                        }
                        fprintf(emitter->output, "    %s 3, 3, 4\n", is_signed ? "divw" : "divwu");
                        break;
                    }
                    case BINARY_REMAINDER: {
                        if (!emitter->strip_safety_checks) {
                            uint32_t_c89 lbl_rem_ok = allocate_label(emitter);
                            fprintf(emitter->output, "    cmpwi 0, 4, 0\n");
                            fprintf(emitter->output, "    bne L_%lu\n", (unsigned long)lbl_rem_ok);
                            fprintf(emitter->output, "    tw 31, 0, 0\n");
                            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_rem_ok);
                        }
                        fprintf(emitter->output, "    %s 5, 3, 4\n", is_signed ? "divw" : "divwu");
                        fprintf(emitter->output, "    mullw 5, 5, 4\n");
                        fprintf(emitter->output, "    subf 3, 5, 3\n");
                        break;
                    }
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

        case EXPR_UNWRAP_OPTIONAL: {
            SemanticType *ot = expr->data.unwrap_optional.operand->resolved_type;
            bool_c89 is_ptr_opt = (ot != NULL && ot->kind == SEM_TYPE_OPTIONAL &&
                                   ot->data.optional_type.is_null_pointer_opt);
            int flag_reg = is_ptr_opt ? 3 : (type_is_three_word(ot) ? 5 : 4);
            emit_expression(emitter, expr->data.unwrap_optional.operand);
            if (!emitter->strip_safety_checks) {
                uint32_t_c89 lbl_ok = allocate_label(emitter);
                fprintf(emitter->output, "    cmpwi 0, %d, 0\n", flag_reg);
                fprintf(emitter->output, "    bne L_%lu\n", (unsigned long)lbl_ok);
                fprintf(emitter->output, "    tw 31, 0, 0\n");
                fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_ok);
            }
            break;
        }

        case EXPR_ORELSE: {
            uint32_t_c89 lbl_done = allocate_label(emitter);
            SemanticType *lt = expr->data.orelse_expr.left->resolved_type;
            bool_c89 is_ptr_opt = (lt != NULL && lt->kind == SEM_TYPE_OPTIONAL &&
                                   lt->data.optional_type.is_null_pointer_opt);
            int flag_reg = is_ptr_opt ? 3 : (type_is_three_word(lt) ? 5 : 4);

            emit_expression(emitter, expr->data.orelse_expr.left);
            fprintf(emitter->output, "    cmpwi 0, %d, 0\n", flag_reg);
            fprintf(emitter->output, "    bne L_%lu\n", (unsigned long)lbl_done);
            if (expr->data.orelse_expr.fallback_stmt != NULL) {
                emit_statement(emitter, expr->data.orelse_expr.fallback_stmt);
            } else if (expr->data.orelse_expr.right != NULL) {
                emit_expression(emitter, expr->data.orelse_expr.right);
            }
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_done);
            break;
        }

        case EXPR_TRY: {
            uint32_t_c89 lbl_ok = allocate_label(emitter);
            bool_c89 op_three = type_is_three_word(expr->data.try_expr.operand->resolved_type);
            bool_c89 ret_three = type_is_three_word(emitter->current_return_type);
            int err_reg = op_three ? 5 : 4;

            emit_expression(emitter, expr->data.try_expr.operand);
            fprintf(emitter->output, "    cmpwi 0, %d, 0\n", err_reg);
            fprintf(emitter->output, "    beq L_%lu\n", (unsigned long)lbl_ok);
            if (emitter->active_defers != NULL) {
                emit_push_reg(emitter, err_reg);
                emit_active_defers(emitter, NULL, BOOL_TRUE);
                emit_pop_into(emitter, ret_three ? 5 : 4);
            } else if (err_reg != (ret_three ? 5 : 4)) {
                fprintf(emitter->output, "    mr %d, %d\n", ret_three ? 5 : 4, err_reg);
            }
            emit_load_immediate(emitter, 3, 0);
            if (ret_three) {
                emit_load_immediate(emitter, 4, 0);
            }
            fprintf(emitter->output, "    b L_%lu\n", (unsigned long)emitter->epilogue_label);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_ok);
            break;
        }

        case EXPR_CATCH: {
            uint32_t_c89 lbl_done = allocate_label(emitter);
            bool_c89 is_three = type_is_three_word(expr->data.catch_expr.left->resolved_type);
            int err_reg = is_three ? 5 : 4;

            emit_expression(emitter, expr->data.catch_expr.left);
            fprintf(emitter->output, "    cmpwi 0, %d, 0\n", err_reg);
            fprintf(emitter->output, "    beq L_%lu\n", (unsigned long)lbl_done);
            if (expr->data.catch_expr.has_capture && expr->data.catch_expr.capture_symbol != NULL) {
                int32_t_c89 off = AIX_LOCAL_BASE_OFFSET + expr->data.catch_expr.capture_symbol->stack_offset;
                fprintf(emitter->output, "    stw %d, %ld(31)\n", err_reg, (long)off);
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
            if (expr->data.field_access.resolved_module_symbol != NULL) {
                SymbolEntry *msym = expr->data.field_access.resolved_module_symbol;
                if (msym->has_const_int_value) {
                    emit_load_immediate(emitter, 3, msym->const_int_value);
                } else {
                    emit_symbol_address(emitter, msym, 11);
                    emit_load_from_addr_reg(emitter, 3, 11, 0, msym->type);
                }
                break;
            }
            if (expr->data.field_access.base->resolved_type != NULL &&
                expr->data.field_access.base->resolved_type->kind == SEM_TYPE_ENUM) {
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
                bool_c89 want_len = string_slice_equals_cstr(expr->data.field_access.field_name, "len");
                if (expr->data.field_access.base->kind == EXPR_IDENTIFIER &&
                    expr->data.field_access.base->data.identifier.resolved_symbol != NULL &&
                    (expr->data.field_access.base->data.identifier.resolved_symbol->kind == SYMBOL_LOCAL_VARIABLE ||
                     expr->data.field_access.base->data.identifier.resolved_symbol->kind == SYMBOL_PARAMETER)) {
                    SymbolEntry *ssym = expr->data.field_access.base->data.identifier.resolved_symbol;
                    if (ssym->allocated_reg2 >= 15) {
                        fprintf(emitter->output, "    mr 3, %d\n",
                                (int)(want_len ? ssym->allocated_reg2 : ssym->allocated_reg));
                        break;
                    }
                    emit_fp_load_word(emitter, 3, AIX_LOCAL_BASE_OFFSET + ssym->stack_offset + (want_len ? 4 : 0));
                    break;
                }
                emit_expression(emitter, expr->data.field_access.base);
                if (want_len) {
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
            SemanticType *ct = expr->data.if_expr.condition->resolved_type;

            emit_expression(emitter, expr->data.if_expr.condition);
            if (expr->data.if_expr.has_capture && ct != NULL && ct->kind == SEM_TYPE_OPTIONAL) {
                bool_c89 is_ptr_opt = ct->data.optional_type.is_null_pointer_opt;
                int flag_reg = is_ptr_opt ? 3 : (type_is_three_word(ct) ? 5 : 4);
                fprintf(emitter->output, "    cmpwi 0, %d, 0\n", flag_reg);
                fprintf(emitter->output, "    beq L_%lu\n", (unsigned long)lbl_else);
                if (expr->data.if_expr.capture_symbol != NULL) {
                    int32_t_c89 coff = AIX_LOCAL_BASE_OFFSET + expr->data.if_expr.capture_symbol->stack_offset;
                    emit_store_to_addr_reg(emitter, 3, 31, coff, expr->data.if_expr.capture_symbol->type);
                }
            } else if (expr->data.if_expr.has_capture && ct != NULL && ct->kind == SEM_TYPE_ERROR_UNION) {
                int err_reg = type_is_three_word(ct) ? 5 : 4;
                fprintf(emitter->output, "    cmpwi 0, %d, 0\n", err_reg);
                fprintf(emitter->output, "    bne L_%lu\n", (unsigned long)lbl_else);
                if (expr->data.if_expr.capture_symbol != NULL) {
                    int32_t_c89 coff = AIX_LOCAL_BASE_OFFSET + expr->data.if_expr.capture_symbol->stack_offset;
                    emit_store_to_addr_reg(emitter, 3, 31, coff, expr->data.if_expr.capture_symbol->type);
                }
            } else {
                fprintf(emitter->output, "    cmpwi 0, 3, 0\n");
                fprintf(emitter->output, "    beq L_%lu\n", (unsigned long)lbl_else);
            }
            emit_expression_as_type(emitter, expr->data.if_expr.then_expr, expr->resolved_type);
            fprintf(emitter->output, "    b L_%lu\n", (unsigned long)lbl_end);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_else);
            if (expr->data.if_expr.has_else_capture && expr->data.if_expr.else_capture_symbol != NULL &&
                ct != NULL && ct->kind == SEM_TYPE_ERROR_UNION) {
                int err_reg = type_is_three_word(ct) ? 5 : 4;
                int32_t_c89 eoff = AIX_LOCAL_BASE_OFFSET + expr->data.if_expr.else_capture_symbol->stack_offset;
                emit_fp_store_word(emitter, err_reg, eoff);
            }
            emit_expression_as_type(emitter, expr->data.if_expr.else_expr, expr->resolved_type);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_end);
            break;
        }

        case EXPR_SWITCH:
            emit_switch(emitter, expr);
            break;

        case EXPR_LABELED_BLOCK: {
            LoopLabels labels;
            uint32_t_c89 lbl_end = allocate_label(emitter);

            labels.label = expr->data.labeled_block.label;
            labels.is_block = BOOL_TRUE;
            labels.continue_label = lbl_end;
            labels.break_label = lbl_end;
            labels.defer_watermark = emitter->active_defers;
            labels.parent = emitter->current_loop;
            emitter->current_loop = &labels;

            emit_statement(emitter, expr->data.labeled_block.body);
            fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_end);

            emitter->current_loop = labels.parent;
            break;
        }

        case EXPR_INLINE_ASM: {
            AsmOperand *op;
            StringSlice reg_names[12];
            int reg_nums[12];
            uint32_t_c89 binding_count = 0U;
            int32_t_c89 in_slots[8];
            uint32_t_c89 in_count = 0U;
            uint32_t_c89 i;
            const char *p;
            const char *end;

            /* Assign r3 for output, r4..r11 for inputs */
            if (expr->data.inline_asm.first_output != NULL && binding_count < 12U) {
                reg_names[binding_count] = expr->data.inline_asm.first_output->symbolic_name;
                reg_nums[binding_count] = 3;
                binding_count += 1U;
            }
            for (op = expr->data.inline_asm.first_input;
                 op != NULL && in_count < 8U && binding_count < 12U;
                 op = op->next) {
                emit_expression(emitter, op->operand_expr);
                in_slots[in_count] = emitter->temp_base_offset + emitter->temp_depth * 4;
                emit_push_r3(emitter);
                reg_names[binding_count] = op->symbolic_name;
                reg_nums[binding_count] = (int)(4U + in_count);
                binding_count += 1U;
                in_count += 1U;
            }

            /* Load evaluated inputs into r4..r11 */
            for (i = 0U; i < in_count; i += 1U) {
                fprintf(emitter->output, "    lwz %d, %ld(31)\n",
                        (int)(4U + i), (long)in_slots[i]);
            }
            emitter->temp_depth -= (int32_t_c89)in_count;

            /* Emit template with %[name] substituted by AIX PowerPC register numbers */
            p = expr->data.inline_asm.template_bytes;
            end = (p != NULL) ? (p + expr->data.inline_asm.template_length) : NULL;
            if (p != NULL && p < end) {
                fprintf(emitter->output, "    ");
                while (p < end) {
                    if (p[0] == '%' && p + 2 < end && p[1] == '[') {
                        const char *nstart = p + 2;
                        const char *nend = nstart;
                        while (nend < end && *nend != ']') {
                            nend += 1;
                        }
                        if (nend < end && *nend == ']') {
                            StringSlice key;
                            bool_c89 matched = BOOL_FALSE;
                            key.data = nstart;
                            key.length = (size_t)(nend - nstart);
                            for (i = 0U; i < binding_count; i += 1U) {
                                if (string_slice_equals(reg_names[i], key)) {
                                    fprintf(emitter->output, "%d", reg_nums[i]);
                                    matched = BOOL_TRUE;
                                    break;
                                }
                            }
                            if (!matched) {
                                fprintf(emitter->output, "3");
                            }
                            p = nend + 1;
                            continue;
                        }
                    }
                    if (*p == '\n') {
                        fprintf(emitter->output, "\n    ");
                    } else {
                        fputc(*p, emitter->output);
                    }
                    p += 1;
                }
                fprintf(emitter->output, "\n");
            }

            /* Store output to variable binding if not (-> Type) */
            if (expr->data.inline_asm.first_output != NULL &&
                !expr->data.inline_asm.first_output->is_return_type &&
                expr->data.inline_asm.first_output->operand_expr != NULL) {
                Expression *dst = expr->data.inline_asm.first_output->operand_expr;
                emit_push_r3(emitter);
                emit_lvalue_address(emitter, dst);
                fprintf(emitter->output, "    mr 5, 3\n");
                emit_pop_into(emitter, 3);
                emit_store_to_addr_reg(emitter, 3, 5, 0, dst->resolved_type);
            }
            break;
        }

        case EXPR_COMPTIME:
            emit_expression(emitter, expr->data.unary.operand);
            break;

        case EXPR_STRUCT_INITIALIZER:
        case EXPR_ARRAY_INITIALIZER: {
            if (expr->resolved_type != NULL && expr->resolved_type->size_bytes > 0U &&
                expr->resolved_type->size_bytes <= 4U) {
                int32_t_c89 tmp_off = emitter->temp_base_offset + emitter->temp_depth * 4;
                emitter->temp_depth += 1;
                emit_initializer_into_addr(emitter, expr, tmp_off, expr->resolved_type);
                emit_fp_load_word(emitter, 3, tmp_off);
                emitter->temp_depth -= 1;
            } else {
                emit_load_immediate(emitter, 3, 0);
            }
            break;
        }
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
    uint32_t_c89 lbl_cond;
    uint32_t_c89 lbl_cont;
    uint32_t_c89 lbl_break;
    int32_t_c89 counter_off;
    int32_t_c89 limit_off;
    int32_t_c89 ptr_off;
    uint32_t_c89 elem_size = 4U;

    if (stmt->data.for_stmt.is_inline && stmt->data.for_stmt.unrolled_block != NULL) {
        emit_statement(emitter, stmt->data.for_stmt.unrolled_block);
        return;
    }

    lbl_cond = allocate_label(emitter);
    lbl_cont = allocate_label(emitter);
    lbl_break = allocate_label(emitter);
    counter_off = AIX_LOCAL_BASE_OFFSET + stmt->data.for_stmt.loop_counter_offset;
    limit_off = AIX_LOCAL_BASE_OFFSET + stmt->data.for_stmt.loop_limit_offset;
    ptr_off = AIX_LOCAL_BASE_OFFSET + stmt->data.for_stmt.loop_ptr_offset;

    labels.label = stmt->data.for_stmt.label;
    labels.is_block = BOOL_FALSE;
    labels.continue_label = lbl_cont;
    labels.break_label = lbl_break;
    labels.defer_watermark = emitter->active_defers;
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
    int32_t_c89 saved_temp_depth;

    if (stmt == NULL) {
        return;
    }
    saved_temp_depth = emitter->temp_depth;

    switch (stmt->kind) {
        case STMT_BLOCK: {
            DeferEntry *saved_defers = emitter->active_defers;
            LoopLabels labels;
            bool_c89 has_label = (stmt->data.block.label.length > 0U);
            uint32_t_c89 lbl_end = 0U;
            Statement *curr;

            if (has_label) {
                lbl_end = allocate_label(emitter);
                labels.label = stmt->data.block.label;
                labels.is_block = BOOL_TRUE;
                labels.continue_label = lbl_end;
                labels.break_label = lbl_end;
                labels.defer_watermark = saved_defers;
                labels.parent = emitter->current_loop;
                emitter->current_loop = &labels;
            }

            for (curr = stmt->data.block.first_stmt; curr != NULL; curr = curr->next) {
                emit_statement(emitter, curr);
            }
            emit_active_defers(emitter, saved_defers, BOOL_FALSE);
            emitter->active_defers = saved_defers;

            if (has_label) {
                fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_end);
                emitter->current_loop = labels.parent;
            }
            break;
        }

        case STMT_VARIABLE_DECL: {
            if (stmt->data.var_decl.is_comptime) {
                break;
            }
            {
                SymbolEntry *sym = stmt->data.var_decl.resolved_symbol;
                if (sym->allocated_reg2 >= 15) {
                    if (stmt->data.var_decl.initializer != NULL &&
                        stmt->data.var_decl.initializer->kind != EXPR_UNDEFINED_LITERAL) {
                        emit_expression_as_type(emitter, stmt->data.var_decl.initializer, sym->type);
                        fprintf(emitter->output, "    mr %d, 3\n", (int)sym->allocated_reg);
                        fprintf(emitter->output, "    mr %d, 4\n", (int)sym->allocated_reg2);
                    }
                } else if (sym->allocated_reg >= 14) {
                    Expression *init_e = stmt->data.var_decl.initializer;
                    if (init_e != NULL && init_e->kind != EXPR_UNDEFINED_LITERAL) {
                        if (init_e->kind == EXPR_INTEGER_LITERAL &&
                            !init_e->data.integer_literal.is_negative &&
                            init_e->data.integer_literal.value_lo <= 32767U) {
                            fprintf(emitter->output, "    li %d, %lu\n", (int)sym->allocated_reg,
                                    (unsigned long)init_e->data.integer_literal.value_lo);
                        } else if (init_e->kind == EXPR_BOOLEAN_LITERAL) {
                            fprintf(emitter->output, "    li %d, %d\n", (int)sym->allocated_reg,
                                    init_e->data.boolean_literal.value ? 1 : 0);
                        } else {
                            emit_expression_as_type(emitter, init_e, sym->type);
                            fprintf(emitter->output, "    mr %d, 3\n", (int)sym->allocated_reg);
                        }
                    }
                } else if (sym->allocated_fpr >= 14) {
                    if (stmt->data.var_decl.initializer != NULL &&
                        stmt->data.var_decl.initializer->kind != EXPR_UNDEFINED_LITERAL) {
                        emit_expression_as_type(emitter, stmt->data.var_decl.initializer, sym->type);
                        fprintf(emitter->output, "    fmr %d, 1\n", (int)sym->allocated_fpr);
                    }
                } else {
                    int32_t_c89 offset = AIX_LOCAL_BASE_OFFSET + sym->stack_offset;
                    emit_initializer_into_addr(emitter, stmt->data.var_decl.initializer, offset, sym->type);
                }
            }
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

            if (stmt->data.assignment.target->kind == EXPR_IDENTIFIER &&
                stmt->data.assignment.target->data.identifier.resolved_symbol != NULL &&
                stmt->data.assignment.target->data.identifier.resolved_symbol->allocated_fpr >= 14) {
                int freg = (int)stmt->data.assignment.target->data.identifier.resolved_symbol->allocated_fpr;
                bool_c89 is_single = type_is_f32(target_type);
                emit_expression_as_type(emitter, stmt->data.assignment.value, target_type);
                switch (op) {
                    case ASSIGN_SIMPLE:   fprintf(emitter->output, "    fmr %d, 1\n", freg); break;
                    case ASSIGN_ADD:      fprintf(emitter->output, "    %s %d, %d, 1\n", is_single ? "fadds" : "fadd", freg, freg); break;
                    case ASSIGN_SUBTRACT: fprintf(emitter->output, "    %s %d, %d, 1\n", is_single ? "fsubs" : "fsub", freg, freg); break;
                    case ASSIGN_MULTIPLY: fprintf(emitter->output, "    %s %d, %d, 1\n", is_single ? "fmuls" : "fmul", freg, freg); break;
                    case ASSIGN_DIVIDE:   fprintf(emitter->output, "    %s %d, %d, 1\n", is_single ? "fdivs" : "fdiv", freg, freg); break;
                    default:              fprintf(emitter->output, "    fmr %d, 1\n", freg); break;
                }
                break;
            }

            if (stmt->data.assignment.target->kind == EXPR_IDENTIFIER &&
                stmt->data.assignment.target->data.identifier.resolved_symbol != NULL &&
                stmt->data.assignment.target->data.identifier.resolved_symbol->allocated_reg2 >= 15) {
                SymbolEntry *ssym = stmt->data.assignment.target->data.identifier.resolved_symbol;
                emit_expression_as_type(emitter, stmt->data.assignment.value, target_type);
                fprintf(emitter->output, "    mr %d, 3\n", (int)ssym->allocated_reg);
                fprintf(emitter->output, "    mr %d, 4\n", (int)ssym->allocated_reg2);
                break;
            }

            if (stmt->data.assignment.target->kind == EXPR_IDENTIFIER &&
                stmt->data.assignment.target->data.identifier.resolved_symbol != NULL &&
                stmt->data.assignment.target->data.identifier.resolved_symbol->allocated_reg >= 14) {
                int reg = (int)stmt->data.assignment.target->data.identifier.resolved_symbol->allocated_reg;
                Expression *val = stmt->data.assignment.value;
                bool_c89 is_signed = type_is_signed_int(target_type);
                if (op == ASSIGN_SIMPLE) {
                    if (val->kind == EXPR_INTEGER_LITERAL &&
                        !val->data.integer_literal.is_negative &&
                        val->data.integer_literal.value_lo <= 32767U) {
                        fprintf(emitter->output, "    li %d, %lu\n", reg,
                                (unsigned long)val->data.integer_literal.value_lo);
                    } else if (val->kind == EXPR_BOOLEAN_LITERAL) {
                        fprintf(emitter->output, "    li %d, %d\n", reg,
                                val->data.boolean_literal.value ? 1 : 0);
                    } else {
                        emit_expression_as_type(emitter, val, target_type);
                        fprintf(emitter->output, "    mr %d, 3\n", reg);
                    }
                    break;
                }
                if ((op == ASSIGN_ADD || op == ASSIGN_ADD_WRAP) &&
                    val->kind == EXPR_INTEGER_LITERAL && !val->data.integer_literal.is_negative &&
                    val->data.integer_literal.value_lo <= 32767U) {
                    fprintf(emitter->output, "    addi %d, %d, %lu\n", reg, reg,
                            (unsigned long)val->data.integer_literal.value_lo);
                    break;
                }
                if ((op == ASSIGN_SUBTRACT || op == ASSIGN_SUBTRACT_WRAP) &&
                    val->kind == EXPR_INTEGER_LITERAL && !val->data.integer_literal.is_negative &&
                    val->data.integer_literal.value_lo <= 32768U) {
                    fprintf(emitter->output, "    addi %d, %d, -%lu\n", reg, reg,
                            (unsigned long)val->data.integer_literal.value_lo);
                    break;
                }
                emit_expression(emitter, val);
                switch (op) {
                    case ASSIGN_ADD:
                    case ASSIGN_ADD_WRAP:      fprintf(emitter->output, "    add %d, %d, 3\n", reg, reg); break;
                    case ASSIGN_SUBTRACT:
                    case ASSIGN_SUBTRACT_WRAP: fprintf(emitter->output, "    subf %d, 3, %d\n", reg, reg); break;
                    case ASSIGN_MULTIPLY:
                    case ASSIGN_MULTIPLY_WRAP: fprintf(emitter->output, "    mullw %d, %d, 3\n", reg, reg); break;
                    case ASSIGN_BITWISE_AND:   fprintf(emitter->output, "    and %d, %d, 3\n", reg, reg); break;
                    case ASSIGN_BITWISE_OR:    fprintf(emitter->output, "    or %d, %d, 3\n", reg, reg); break;
                    case ASSIGN_BITWISE_XOR:   fprintf(emitter->output, "    xor %d, %d, 3\n", reg, reg); break;
                    case ASSIGN_SHIFT_LEFT:    fprintf(emitter->output, "    slw %d, %d, 3\n", reg, reg); break;
                    case ASSIGN_SHIFT_RIGHT:   fprintf(emitter->output, "    %s %d, %d, 3\n", is_signed ? "sraw" : "srw", reg, reg); break;
                    case ASSIGN_DIVIDE:        fprintf(emitter->output, "    %s %d, %d, 3\n", is_signed ? "divw" : "divwu", reg, reg); break;
                    case ASSIGN_REMAINDER:
                        fprintf(emitter->output, "    %s 5, %d, 3\n", is_signed ? "divw" : "divwu", reg);
                        fprintf(emitter->output, "    mullw 5, 5, 3\n");
                        fprintf(emitter->output, "    subf %d, 5, %d\n", reg, reg);
                        break;
                    default:
                        fprintf(emitter->output, "    mr %d, 3\n", reg);
                        break;
                }
                break;
            }

            if (op == ASSIGN_SIMPLE &&
                target_type != NULL &&
                (target_type->kind == SEM_TYPE_STRUCT ||
                 target_type->kind == SEM_TYPE_UNION ||
                 target_type->kind == SEM_TYPE_ARRAY)) {
                Expression *rhs_expr = stmt->data.assignment.value;
                if (rhs_expr->kind == EXPR_STRUCT_INITIALIZER ||
                    rhs_expr->kind == EXPR_ARRAY_INITIALIZER ||
                    rhs_expr->kind == EXPR_CALL ||
                    rhs_expr->kind == EXPR_BUILTIN_CALL) {
                    int32_t_c89 tmp_off = emitter->temp_base_offset + emitter->temp_depth * 4;
                    uint32_t_c89 words = (target_type->size_bytes + 3U) / 4U;
                    emitter->temp_depth += (int32_t_c89)words;
                    emit_initializer_into_addr(emitter, rhs_expr, tmp_off, target_type);
                    emit_lvalue_address(emitter, stmt->data.assignment.target);
                    emit_load_frame_addr(emitter, 4, tmp_off);
                    emit_copy_bytes(emitter, 3, 4, target_type->size_bytes);
                    emitter->temp_depth -= (int32_t_c89)words;
                } else {
                    emit_lvalue_address(emitter, stmt->data.assignment.target);
                    emit_push_r3(emitter);
                    emit_lvalue_address(emitter, rhs_expr);
                    fprintf(emitter->output, "    mr 4, 3\n");
                    emit_pop_into(emitter, 3);
                    emit_copy_bytes(emitter, 3, 4, target_type->size_bytes);
                }
                break;
            }

            emit_lvalue_address(emitter, stmt->data.assignment.target);
            emit_push_r3(emitter);

            if (op == ASSIGN_SIMPLE) {
                emit_expression_as_type(emitter, stmt->data.assignment.value, target_type);
                emit_pop_into(emitter, 5);
                emit_store_to_addr_reg(emitter, 3, 5, 0, target_type);
            } else if (type_is_float(target_type)) {
                bool_c89 is_single = type_is_f32(target_type);
                emit_expression(emitter, stmt->data.assignment.value);
                fprintf(emitter->output, "    fmr 2, 1\n");
                emit_pop_into(emitter, 5);
                emit_load_from_addr_reg(emitter, 3, 5, 0, target_type);
                switch (op) {
                    case ASSIGN_ADD:      fprintf(emitter->output, "    %s 1, 1, 2\n", is_single ? "fadds" : "fadd"); break;
                    case ASSIGN_SUBTRACT: fprintf(emitter->output, "    %s 1, 1, 2\n", is_single ? "fsubs" : "fsub"); break;
                    case ASSIGN_MULTIPLY: fprintf(emitter->output, "    %s 1, 1, 2\n", is_single ? "fmuls" : "fmul"); break;
                    case ASSIGN_DIVIDE:   fprintf(emitter->output, "    %s 1, 1, 2\n", is_single ? "fdivs" : "fdiv"); break;
                    default: break;
                }
                emit_store_to_addr_reg(emitter, 3, 5, 0, target_type);
            } else if (type_is_64_int(target_type)) {
                emit_expression_as_type(emitter, stmt->data.assignment.value, target_type);
                fprintf(emitter->output, "    mr 5, 3\n");
                fprintf(emitter->output, "    mr 6, 4\n");
                emit_pop_into(emitter, 11);
                emit_load_from_addr_reg(emitter, 3, 11, 0, target_type);
                if (op == ASSIGN_ADD || op == ASSIGN_ADD_WRAP) {
                    fprintf(emitter->output, "    addc 4, 4, 6\n");
                    fprintf(emitter->output, "    adde 3, 3, 5\n");
                } else if (op == ASSIGN_SUBTRACT || op == ASSIGN_SUBTRACT_WRAP) {
                    fprintf(emitter->output, "    subfc 4, 6, 4\n");
                    fprintf(emitter->output, "    subfe 3, 5, 3\n");
                }
                emit_store_to_addr_reg(emitter, 3, 11, 0, target_type);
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
            uint32_t_c89 lbl_else;
            uint32_t_c89 lbl_end;
            SemanticType *ct;
            bool_c89 is_non_ptr_opt;

            if (stmt->data.if_stmt.comptime_known) {
                if (stmt->data.if_stmt.comptime_cond_value) {
                    emit_statement(emitter, stmt->data.if_stmt.then_branch);
                } else if (stmt->data.if_stmt.else_branch != NULL) {
                    emit_statement(emitter, stmt->data.if_stmt.else_branch);
                }
                break;
            }

            lbl_else = allocate_label(emitter);
            lbl_end = allocate_label(emitter);
            ct = stmt->data.if_stmt.condition->resolved_type;
            is_non_ptr_opt = (stmt->data.if_stmt.has_capture && ct != NULL &&
                              ct->kind == SEM_TYPE_OPTIONAL &&
                              !ct->data.optional_type.is_null_pointer_opt);

            emit_expression(emitter, stmt->data.if_stmt.condition);
            fprintf(emitter->output, "    cmpwi 0, %d, 0\n",
                    is_non_ptr_opt ? (type_is_three_word(ct) ? 5 : 4) : 3);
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
            if (stmt->data.while_stmt.is_inline && stmt->data.while_stmt.unrolled_block != NULL) {
                emit_statement(emitter, stmt->data.while_stmt.unrolled_block);
                break;
            }
            {
            LoopLabels labels;
            uint32_t_c89 lbl_cond = allocate_label(emitter);
            uint32_t_c89 lbl_cont = allocate_label(emitter);
            uint32_t_c89 lbl_break = allocate_label(emitter);
            SemanticType *ct = stmt->data.while_stmt.condition->resolved_type;
            bool_c89 is_non_ptr_opt = (stmt->data.while_stmt.has_capture && ct != NULL &&
                                       ct->kind == SEM_TYPE_OPTIONAL &&
                                       !ct->data.optional_type.is_null_pointer_opt);

            labels.label = stmt->data.while_stmt.label;
            labels.is_block = BOOL_FALSE;
            labels.continue_label = lbl_cont;
            labels.break_label = lbl_break;
            labels.defer_watermark = emitter->active_defers;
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
            }
            break;
        }

        case STMT_FOR:
            emit_for_statement(emitter, stmt);
            break;

        case STMT_RETURN: {
            bool_c89 returning_error = BOOL_FALSE;
            if (stmt->data.return_stmt.value != NULL &&
                type_uses_sret(emitter->current_return_type) &&
                emitter->current_sret_slot_offset >= 0) {
                Expression *rval = stmt->data.return_stmt.value;
                int32_t_c89 sret_off = AIX_LOCAL_BASE_OFFSET + emitter->current_sret_slot_offset;
                if (rval->kind == EXPR_STRUCT_INITIALIZER &&
                    (emitter->current_return_type->kind == SEM_TYPE_STRUCT ||
                     emitter->current_return_type->kind == SEM_TYPE_UNION)) {
                    /* Populate *sret_ptr directly (safe for arbitrarily large structs) */
                    FieldInitializer *finit;
                    SemanticStructField *fields = (emitter->current_return_type->kind == SEM_TYPE_STRUCT)
                                                      ? emitter->current_return_type->data.struct_type.first_field
                                                      : emitter->current_return_type->data.union_type.first_field;
                    emit_fp_load_word(emitter, 11, sret_off);
                    emit_zero_bytes(emitter, 11, emitter->current_return_type->size_bytes);
                    for (finit = rval->data.struct_init.first_field; finit != NULL; finit = finit->next) {
                        SemanticStructField *sfield;
                        for (sfield = fields; sfield != NULL; sfield = sfield->next) {
                            if (string_slice_equals(sfield->name, finit->field_name)) {
                                int32_t_c89 foff = (int32_t_c89)sfield->byte_offset;
                                if (emitter->current_return_type->kind == SEM_TYPE_UNION &&
                                    emitter->current_return_type->data.union_type.is_tagged) {
                                    emit_fp_load_word(emitter, 11, sret_off);
                                    emit_load_immediate(emitter, 3, sfield->tag_value);
                                    fprintf(emitter->output, "    stw 3, 0(11)\n");
                                }
                                if (sfield->field_type->kind == SEM_TYPE_VOID) {
                                    /* void union payload */
                                } else if (sfield->field_type->kind == SEM_TYPE_STRUCT ||
                                           sfield->field_type->kind == SEM_TYPE_UNION ||
                                           sfield->field_type->kind == SEM_TYPE_ARRAY) {
                                    int32_t_c89 tmp_off = emitter->temp_base_offset + emitter->temp_depth * 4;
                                    uint32_t_c89 words = (sfield->field_type->size_bytes + 3U) / 4U;
                                    emitter->temp_depth += (int32_t_c89)words;
                                    emit_initializer_into_addr(emitter, finit->value, tmp_off, sfield->field_type);
                                    emit_fp_load_word(emitter, 3, sret_off);
                                    if (foff != 0) {
                                        if (foff >= -32768 && foff <= 32767) {
                                            fprintf(emitter->output, "    addi 3, 3, %ld\n", (long)foff);
                                        } else {
                                            emit_load_immediate(emitter, 12, foff);
                                            fprintf(emitter->output, "    add 3, 3, 12\n");
                                        }
                                    }
                                    emit_load_frame_addr(emitter, 4, tmp_off);
                                    emit_copy_bytes(emitter, 3, 4, sfield->field_type->size_bytes);
                                    emitter->temp_depth -= (int32_t_c89)words;
                                } else {
                                    emit_expression_as_type(emitter, finit->value, sfield->field_type);
                                    emit_fp_load_word(emitter, 11, sret_off);
                                    emit_store_to_addr_reg(emitter, 3, 11, foff, sfield->field_type);
                                }
                                break;
                            }
                        }
                    }
                } else if (rval->kind == EXPR_STRUCT_INITIALIZER ||
                           rval->kind == EXPR_ARRAY_INITIALIZER ||
                           rval->kind == EXPR_CALL ||
                           rval->kind == EXPR_BUILTIN_CALL) {
                    /* Initialize fields into temporary slot, then copy to *sret_ptr */
                    int32_t_c89 tmp_off = emitter->temp_base_offset + emitter->temp_depth * 4;
                    uint32_t_c89 words = (emitter->current_return_type->size_bytes + 3U) / 4U;
                    emitter->temp_depth += (int32_t_c89)words;
                    emit_initializer_into_addr(emitter, rval, tmp_off, emitter->current_return_type);
                    emit_fp_load_word(emitter, 3, sret_off);
                    emit_load_frame_addr(emitter, 4, tmp_off);
                    emit_copy_bytes(emitter, 3, 4, emitter->current_return_type->size_bytes);
                    emitter->temp_depth -= (int32_t_c89)words;
                } else {
                    emit_lvalue_address(emitter, rval);
                    fprintf(emitter->output, "    mr 4, 3\n");
                    fprintf(emitter->output, "    lwz 3, %ld(31)\n", (long)sret_off);
                    emit_copy_bytes(emitter, 3, 4, emitter->current_return_type->size_bytes);
                }
                emit_active_defers(emitter, NULL, BOOL_FALSE);
                fprintf(emitter->output, "    lwz 3, %ld(31)\n", (long)sret_off);
                fprintf(emitter->output, "    b L_%lu\n", (unsigned long)emitter->epilogue_label);
                break;
            }
            if (stmt->data.return_stmt.value != NULL) {
                if (stmt->data.return_stmt.value->resolved_type != NULL &&
                    stmt->data.return_stmt.value->resolved_type->kind == SEM_TYPE_ERROR_SET) {
                    returning_error = BOOL_TRUE;
                }
                emit_expression_as_type(emitter, stmt->data.return_stmt.value, emitter->current_return_type);
                if (emitter->active_defers != NULL) {
                    if (type_is_float(emitter->current_return_type)) {
                        emit_push_f1(emitter);
                        emit_active_defers(emitter, NULL, returning_error);
                        emit_pop_fp_into(emitter, 1);
                    } else {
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

        case STMT_BREAK: {
            LoopLabels *target = find_target_label(emitter,
                                                   stmt->data.break_stmt.target_label,
                                                   (stmt->data.break_stmt.target_label.length == 0U));
            if (stmt->data.break_stmt.value != NULL) {
                emit_expression(emitter, stmt->data.break_stmt.value);
            }
            if (target != NULL) {
                if (emitter->active_defers != target->defer_watermark) {
                    if (stmt->data.break_stmt.value != NULL) {
                        emit_push_reg(emitter, 3);
                        emit_active_defers(emitter, target->defer_watermark, BOOL_FALSE);
                        emit_pop_into(emitter, 3);
                    } else {
                        emit_active_defers(emitter, target->defer_watermark, BOOL_FALSE);
                    }
                }
                fprintf(emitter->output, "    b L_%lu\n", (unsigned long)target->break_label);
            }
            break;
        }

        case STMT_CONTINUE: {
            LoopLabels *target = find_target_label(emitter,
                                                   stmt->data.continue_stmt.target_label,
                                                   BOOL_TRUE);
            if (target != NULL) {
                fprintf(emitter->output, "    b L_%lu\n", (unsigned long)target->continue_label);
            }
            break;
        }

        case STMT_COMPTIME:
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
    emitter->temp_depth = saved_temp_depth;
}

/* --------------------------------------------------------------------------
 * PowerPC 604e intra-function callee-saved GPR (r14..r30) & FPR (f14..f23) allocation
 * -------------------------------------------------------------------------- */

static bool_c89 sym_is_regalloc_eligible(const SymbolEntry *sym) {
    if (sym == NULL || sym->is_address_taken || sym->has_const_int_value ||
        sym->allocated_reg != 0 || sym->allocated_fpr != 0) {
        return BOOL_FALSE;
    }
    if (sym->kind != SYMBOL_LOCAL_VARIABLE && sym->kind != SYMBOL_PARAMETER) {
        return BOOL_FALSE;
    }
    if (sym->type == NULL) {
        return BOOL_FALSE;
    }
    if (sym->type->kind == SEM_TYPE_BOOL) {
        return BOOL_TRUE;
    }
    if (sym->type->size_bytes != 4U) {
        return BOOL_FALSE;
    }
    if (sym->type->kind == SEM_TYPE_INTEGER && sym->type->data.integer.bit_width == 32U) {
        return BOOL_TRUE;
    }
    if (sym->type->kind == SEM_TYPE_POINTER || sym->type->kind == SEM_TYPE_ENUM) {
        return BOOL_TRUE;
    }
    return BOOL_FALSE;
}

static bool_c89 sym_is_slice_regalloc_eligible(const SymbolEntry *sym) {
    if (sym == NULL || sym->is_address_taken || sym->has_const_int_value ||
        sym->allocated_reg != 0 || sym->allocated_reg2 != 0 || sym->allocated_fpr != 0) {
        return BOOL_FALSE;
    }
    if (sym->kind != SYMBOL_LOCAL_VARIABLE && sym->kind != SYMBOL_PARAMETER) {
        return BOOL_FALSE;
    }
    return (sym->type != NULL && sym->type->kind == SEM_TYPE_SLICE) ? BOOL_TRUE : BOOL_FALSE;
}

static bool_c89 sym_is_fpr_alloc_eligible(const SymbolEntry *sym) {
    if (sym == NULL || sym->is_address_taken || sym->has_const_int_value ||
        sym->allocated_reg != 0 || sym->allocated_fpr != 0) {
        return BOOL_FALSE;
    }
    if (sym->kind != SYMBOL_LOCAL_VARIABLE && sym->kind != SYMBOL_PARAMETER) {
        return BOOL_FALSE;
    }
    if (sym->type == NULL || sym->type->kind != SEM_TYPE_FLOAT) {
        return BOOL_FALSE;
    }
    return (sym->type->data.float_type.bit_width == 32U ||
            sym->type->data.float_type.bit_width == 64U) ? BOOL_TRUE : BOOL_FALSE;
}

static void mark_addr_taken_stmt(Statement *stmt);

static void mark_addr_taken_expr(Expression *expr) {
    if (expr == NULL) {
        return;
    }
    switch (expr->kind) {
        case EXPR_UNARY:
            if (expr->data.unary.op == UNARY_ADDRESS_OF &&
                expr->data.unary.operand != NULL &&
                expr->data.unary.operand->kind == EXPR_IDENTIFIER &&
                expr->data.unary.operand->data.identifier.resolved_symbol != NULL) {
                expr->data.unary.operand->data.identifier.resolved_symbol->is_address_taken = BOOL_TRUE;
            }
            mark_addr_taken_expr(expr->data.unary.operand);
            break;
        case EXPR_COMPTIME:
            mark_addr_taken_expr(expr->data.unary.operand);
            break;
        case EXPR_BINARY:
            mark_addr_taken_expr(expr->data.binary.left);
            mark_addr_taken_expr(expr->data.binary.right);
            break;
        case EXPR_CALL: {
            ExpressionListItem *arg;
            if (expr->data.call.receiver_needs_address &&
                expr->data.call.method_receiver != NULL &&
                expr->data.call.method_receiver->kind == EXPR_IDENTIFIER &&
                expr->data.call.method_receiver->data.identifier.resolved_symbol != NULL) {
                expr->data.call.method_receiver->data.identifier.resolved_symbol->is_address_taken = BOOL_TRUE;
            }
            mark_addr_taken_expr(expr->data.call.callee);
            mark_addr_taken_expr(expr->data.call.method_receiver);
            for (arg = expr->data.call.first_arg; arg != NULL; arg = arg->next) {
                mark_addr_taken_expr(arg->expression);
            }
            break;
        }
        case EXPR_BUILTIN_CALL: {
            ExpressionListItem *arg;
            for (arg = expr->data.builtin_call.first_arg; arg != NULL; arg = arg->next) {
                mark_addr_taken_expr(arg->expression);
            }
            break;
        }
        case EXPR_INDEX:
            if (expr->data.index_access.base != NULL &&
                expr->data.index_access.base->kind == EXPR_IDENTIFIER &&
                expr->data.index_access.base->data.identifier.resolved_symbol != NULL &&
                expr->data.index_access.base->resolved_type != NULL &&
                expr->data.index_access.base->resolved_type->kind != SEM_TYPE_POINTER &&
                expr->data.index_access.base->resolved_type->kind != SEM_TYPE_SLICE) {
                expr->data.index_access.base->data.identifier.resolved_symbol->is_address_taken = BOOL_TRUE;
            }
            mark_addr_taken_expr(expr->data.index_access.base);
            mark_addr_taken_expr(expr->data.index_access.index);
            break;
        case EXPR_SLICE:
            if (expr->data.slice_expr.base != NULL &&
                expr->data.slice_expr.base->kind == EXPR_IDENTIFIER &&
                expr->data.slice_expr.base->data.identifier.resolved_symbol != NULL &&
                expr->data.slice_expr.base->resolved_type != NULL &&
                expr->data.slice_expr.base->resolved_type->kind != SEM_TYPE_POINTER &&
                expr->data.slice_expr.base->resolved_type->kind != SEM_TYPE_SLICE) {
                expr->data.slice_expr.base->data.identifier.resolved_symbol->is_address_taken = BOOL_TRUE;
            }
            mark_addr_taken_expr(expr->data.slice_expr.base);
            mark_addr_taken_expr(expr->data.slice_expr.start_expr);
            mark_addr_taken_expr(expr->data.slice_expr.end_expr);
            break;
        case EXPR_FIELD_ACCESS:
            if (expr->data.field_access.base != NULL &&
                expr->data.field_access.base->kind == EXPR_IDENTIFIER &&
                expr->data.field_access.base->data.identifier.resolved_symbol != NULL &&
                expr->data.field_access.base->resolved_type != NULL &&
                expr->data.field_access.base->resolved_type->kind != SEM_TYPE_POINTER &&
                expr->data.field_access.base->resolved_type->kind != SEM_TYPE_SLICE) {
                expr->data.field_access.base->data.identifier.resolved_symbol->is_address_taken = BOOL_TRUE;
            }
            mark_addr_taken_expr(expr->data.field_access.base);
            break;
        case EXPR_DEREFERENCE:
            mark_addr_taken_expr(expr->data.dereference.operand);
            break;
        case EXPR_UNWRAP_OPTIONAL:
            mark_addr_taken_expr(expr->data.unwrap_optional.operand);
            break;
        case EXPR_ORELSE:
            mark_addr_taken_expr(expr->data.orelse_expr.left);
            mark_addr_taken_expr(expr->data.orelse_expr.right);
            mark_addr_taken_stmt(expr->data.orelse_expr.fallback_stmt);
            break;
        case EXPR_TRY:
            mark_addr_taken_expr(expr->data.try_expr.operand);
            break;
        case EXPR_CATCH:
            mark_addr_taken_expr(expr->data.catch_expr.left);
            mark_addr_taken_expr(expr->data.catch_expr.fallback_expr);
            mark_addr_taken_stmt(expr->data.catch_expr.fallback_stmt);
            break;
        case EXPR_IF:
            mark_addr_taken_expr(expr->data.if_expr.condition);
            mark_addr_taken_expr(expr->data.if_expr.then_expr);
            mark_addr_taken_expr(expr->data.if_expr.else_expr);
            break;
        case EXPR_SWITCH: {
            SwitchProng *p;
            mark_addr_taken_expr(expr->data.switch_expr.subject);
            for (p = expr->data.switch_expr.first_prong; p != NULL; p = p->next) {
                mark_addr_taken_expr(p->result_expr);
                mark_addr_taken_stmt(p->result_stmt);
            }
            break;
        }
        case EXPR_LABELED_BLOCK:
            mark_addr_taken_stmt(expr->data.labeled_block.body);
            break;
        case EXPR_STRUCT_INITIALIZER: {
            FieldInitializer *fi;
            for (fi = expr->data.struct_init.first_field; fi != NULL; fi = fi->next) {
                mark_addr_taken_expr(fi->value);
            }
            break;
        }
        case EXPR_ARRAY_INITIALIZER: {
            ExpressionListItem *item;
            for (item = expr->data.array_init.first_elem; item != NULL; item = item->next) {
                mark_addr_taken_expr(item->expression);
            }
            break;
        }
        case EXPR_INLINE_ASM: {
            AsmOperand *op;
            for (op = expr->data.inline_asm.first_input; op != NULL; op = op->next) {
                if (op->operand_expr != NULL && op->operand_expr->kind == EXPR_IDENTIFIER &&
                    op->operand_expr->data.identifier.resolved_symbol != NULL) {
                    op->operand_expr->data.identifier.resolved_symbol->is_address_taken = BOOL_TRUE;
                }
                mark_addr_taken_expr(op->operand_expr);
            }
            for (op = expr->data.inline_asm.first_output; op != NULL; op = op->next) {
                if (op->operand_expr != NULL && op->operand_expr->kind == EXPR_IDENTIFIER &&
                    op->operand_expr->data.identifier.resolved_symbol != NULL) {
                    op->operand_expr->data.identifier.resolved_symbol->is_address_taken = BOOL_TRUE;
                }
                mark_addr_taken_expr(op->operand_expr);
            }
            break;
        }
        default:
            break;
    }
}

static void mark_addr_taken_stmt(Statement *stmt) {
    if (stmt == NULL) {
        return;
    }
    switch (stmt->kind) {
        case STMT_BLOCK: {
            Statement *s;
            for (s = stmt->data.block.first_stmt; s != NULL; s = s->next) {
                mark_addr_taken_stmt(s);
            }
            break;
        }
        case STMT_VARIABLE_DECL:
            mark_addr_taken_expr(stmt->data.var_decl.initializer);
            break;
        case STMT_ASSIGNMENT:
            mark_addr_taken_expr(stmt->data.assignment.target);
            mark_addr_taken_expr(stmt->data.assignment.value);
            break;
        case STMT_EXPRESSION:
            mark_addr_taken_expr(stmt->data.expr_stmt.expression);
            break;
        case STMT_IF:
            mark_addr_taken_expr(stmt->data.if_stmt.condition);
            mark_addr_taken_stmt(stmt->data.if_stmt.then_branch);
            mark_addr_taken_stmt(stmt->data.if_stmt.else_branch);
            break;
        case STMT_WHILE:
            if (stmt->data.while_stmt.unrolled_block != NULL) {
                mark_addr_taken_stmt(stmt->data.while_stmt.unrolled_block);
            } else {
                mark_addr_taken_expr(stmt->data.while_stmt.condition);
                mark_addr_taken_stmt(stmt->data.while_stmt.continue_stmt);
                mark_addr_taken_stmt(stmt->data.while_stmt.body);
            }
            break;
        case STMT_FOR:
            if (stmt->data.for_stmt.unrolled_block != NULL) {
                mark_addr_taken_stmt(stmt->data.for_stmt.unrolled_block);
            } else {
                mark_addr_taken_expr(stmt->data.for_stmt.iterable);
                mark_addr_taken_expr(stmt->data.for_stmt.range_end);
                mark_addr_taken_expr(stmt->data.for_stmt.index_start);
                mark_addr_taken_stmt(stmt->data.for_stmt.body);
            }
            break;
        case STMT_RETURN:
            mark_addr_taken_expr(stmt->data.return_stmt.value);
            break;
        case STMT_BREAK:
            mark_addr_taken_expr(stmt->data.break_stmt.value);
            break;
        case STMT_DEFER:
        case STMT_ERRDEFER:
            mark_addr_taken_stmt(stmt->data.defer_stmt.deferred_stmt);
            break;
        default:
            break;
    }
}

static void assign_regalloc_locals_stmt(Statement *stmt, int *num_alloc_regs, int *num_alloc_fprs) {
    if (stmt == NULL || (*num_alloc_regs >= 17 && *num_alloc_fprs >= 10)) {
        return;
    }
    switch (stmt->kind) {
        case STMT_BLOCK: {
            Statement *s;
            for (s = stmt->data.block.first_stmt; s != NULL; s = s->next) {
                assign_regalloc_locals_stmt(s, num_alloc_regs, num_alloc_fprs);
            }
            break;
        }
        case STMT_VARIABLE_DECL:
            if (!stmt->data.var_decl.is_comptime) {
                if (*num_alloc_regs < 17 && sym_is_regalloc_eligible(stmt->data.var_decl.resolved_symbol)) {
                    stmt->data.var_decl.resolved_symbol->allocated_reg = 14 + *num_alloc_regs;
                    *num_alloc_regs += 1;
                } else if (*num_alloc_regs + 2 <= 17 && sym_is_slice_regalloc_eligible(stmt->data.var_decl.resolved_symbol)) {
                    stmt->data.var_decl.resolved_symbol->allocated_reg = 14 + *num_alloc_regs;
                    stmt->data.var_decl.resolved_symbol->allocated_reg2 = 15 + *num_alloc_regs;
                    *num_alloc_regs += 2;
                } else if (*num_alloc_fprs < 10 && sym_is_fpr_alloc_eligible(stmt->data.var_decl.resolved_symbol)) {
                    stmt->data.var_decl.resolved_symbol->allocated_fpr = 14 + *num_alloc_fprs;
                    *num_alloc_fprs += 1;
                }
            }
            break;
        case STMT_IF:
            assign_regalloc_locals_stmt(stmt->data.if_stmt.then_branch, num_alloc_regs, num_alloc_fprs);
            assign_regalloc_locals_stmt(stmt->data.if_stmt.else_branch, num_alloc_regs, num_alloc_fprs);
            break;
        case STMT_WHILE:
            if (stmt->data.while_stmt.unrolled_block != NULL) {
                assign_regalloc_locals_stmt(stmt->data.while_stmt.unrolled_block, num_alloc_regs, num_alloc_fprs);
            } else {
                assign_regalloc_locals_stmt(stmt->data.while_stmt.body, num_alloc_regs, num_alloc_fprs);
            }
            break;
        case STMT_FOR:
            if (stmt->data.for_stmt.unrolled_block != NULL) {
                assign_regalloc_locals_stmt(stmt->data.for_stmt.unrolled_block, num_alloc_regs, num_alloc_fprs);
            } else {
                assign_regalloc_locals_stmt(stmt->data.for_stmt.body, num_alloc_regs, num_alloc_fprs);
            }
            break;
        default:
            break;
    }
}

static bool_c89 fn_may_call_stmt(Statement *stmt);

static bool_c89 type_needs_helper_bl(const SemanticType *t) {
    if (t == NULL) return BOOL_FALSE;
    return (type_is_f16(t) || type_is_f80(t) || type_is_f128(t) || type_is_128_int(t)) ? BOOL_TRUE : BOOL_FALSE;
}

static bool_c89 fn_may_call_expr(Expression *expr) {
    if (expr == NULL) return BOOL_FALSE;
    if (type_needs_helper_bl(expr->resolved_type)) return BOOL_TRUE;
    switch (expr->kind) {
        case EXPR_CALL:
        case EXPR_INLINE_ASM:
            return BOOL_TRUE;
        case EXPR_UNARY:
        case EXPR_COMPTIME:
            return fn_may_call_expr(expr->data.unary.operand);
        case EXPR_BINARY:
            return (fn_may_call_expr(expr->data.binary.left) || fn_may_call_expr(expr->data.binary.right))
                       ? BOOL_TRUE : BOOL_FALSE;
        case EXPR_BUILTIN_CALL: {
            ExpressionListItem *arg;
            for (arg = expr->data.builtin_call.first_arg; arg != NULL; arg = arg->next) {
                if (fn_may_call_expr(arg->expression)) return BOOL_TRUE;
            }
            return BOOL_FALSE;
        }
        case EXPR_INDEX:
            return (fn_may_call_expr(expr->data.index_access.base) || fn_may_call_expr(expr->data.index_access.index))
                       ? BOOL_TRUE : BOOL_FALSE;
        case EXPR_SLICE:
            return (fn_may_call_expr(expr->data.slice_expr.base) ||
                    fn_may_call_expr(expr->data.slice_expr.start_expr) ||
                    fn_may_call_expr(expr->data.slice_expr.end_expr)) ? BOOL_TRUE : BOOL_FALSE;
        case EXPR_FIELD_ACCESS:
            return fn_may_call_expr(expr->data.field_access.base);
        case EXPR_DEREFERENCE:
            return fn_may_call_expr(expr->data.dereference.operand);
        case EXPR_UNWRAP_OPTIONAL:
            return fn_may_call_expr(expr->data.unwrap_optional.operand);
        case EXPR_ORELSE:
            return (fn_may_call_expr(expr->data.orelse_expr.left) ||
                    fn_may_call_expr(expr->data.orelse_expr.right) ||
                    fn_may_call_stmt(expr->data.orelse_expr.fallback_stmt)) ? BOOL_TRUE : BOOL_FALSE;
        case EXPR_TRY:
            return fn_may_call_expr(expr->data.try_expr.operand);
        case EXPR_CATCH:
            return (fn_may_call_expr(expr->data.catch_expr.left) ||
                    fn_may_call_expr(expr->data.catch_expr.fallback_expr) ||
                    fn_may_call_stmt(expr->data.catch_expr.fallback_stmt)) ? BOOL_TRUE : BOOL_FALSE;
        case EXPR_IF:
            return (fn_may_call_expr(expr->data.if_expr.condition) ||
                    fn_may_call_expr(expr->data.if_expr.then_expr) ||
                    fn_may_call_expr(expr->data.if_expr.else_expr)) ? BOOL_TRUE : BOOL_FALSE;
        case EXPR_SWITCH: {
            SwitchProng *p;
            if (fn_may_call_expr(expr->data.switch_expr.subject)) return BOOL_TRUE;
            for (p = expr->data.switch_expr.first_prong; p != NULL; p = p->next) {
                if (fn_may_call_expr(p->result_expr) || fn_may_call_stmt(p->result_stmt)) return BOOL_TRUE;
            }
            return BOOL_FALSE;
        }
        case EXPR_LABELED_BLOCK:
            return fn_may_call_stmt(expr->data.labeled_block.body);
        case EXPR_STRUCT_INITIALIZER: {
            FieldInitializer *fi;
            for (fi = expr->data.struct_init.first_field; fi != NULL; fi = fi->next) {
                if (fn_may_call_expr(fi->value)) return BOOL_TRUE;
            }
            return BOOL_FALSE;
        }
        case EXPR_ARRAY_INITIALIZER: {
            ExpressionListItem *item;
            for (item = expr->data.array_init.first_elem; item != NULL; item = item->next) {
                if (fn_may_call_expr(item->expression)) return BOOL_TRUE;
            }
            return BOOL_FALSE;
        }
        default:
            return BOOL_FALSE;
    }
}

static bool_c89 fn_may_call_stmt(Statement *stmt) {
    if (stmt == NULL) return BOOL_FALSE;
    switch (stmt->kind) {
        case STMT_BLOCK: {
            Statement *s;
            for (s = stmt->data.block.first_stmt; s != NULL; s = s->next) {
                if (fn_may_call_stmt(s)) return BOOL_TRUE;
            }
            return BOOL_FALSE;
        }
        case STMT_VARIABLE_DECL:
            if (stmt->data.var_decl.resolved_symbol != NULL &&
                type_needs_helper_bl(stmt->data.var_decl.resolved_symbol->type)) {
                return BOOL_TRUE;
            }
            return fn_may_call_expr(stmt->data.var_decl.initializer);
        case STMT_ASSIGNMENT:
            return (fn_may_call_expr(stmt->data.assignment.target) ||
                    fn_may_call_expr(stmt->data.assignment.value)) ? BOOL_TRUE : BOOL_FALSE;
        case STMT_EXPRESSION:
            return fn_may_call_expr(stmt->data.expr_stmt.expression);
        case STMT_IF:
            return (fn_may_call_expr(stmt->data.if_stmt.condition) ||
                    fn_may_call_stmt(stmt->data.if_stmt.then_branch) ||
                    fn_may_call_stmt(stmt->data.if_stmt.else_branch)) ? BOOL_TRUE : BOOL_FALSE;
        case STMT_WHILE:
            if (stmt->data.while_stmt.unrolled_block != NULL) {
                return fn_may_call_stmt(stmt->data.while_stmt.unrolled_block);
            }
            return (fn_may_call_expr(stmt->data.while_stmt.condition) ||
                    fn_may_call_stmt(stmt->data.while_stmt.continue_stmt) ||
                    fn_may_call_stmt(stmt->data.while_stmt.body)) ? BOOL_TRUE : BOOL_FALSE;
        case STMT_FOR:
            if (stmt->data.for_stmt.unrolled_block != NULL) {
                return fn_may_call_stmt(stmt->data.for_stmt.unrolled_block);
            }
            return (fn_may_call_expr(stmt->data.for_stmt.iterable) ||
                    fn_may_call_expr(stmt->data.for_stmt.range_end) ||
                    fn_may_call_expr(stmt->data.for_stmt.index_start) ||
                    fn_may_call_stmt(stmt->data.for_stmt.body)) ? BOOL_TRUE : BOOL_FALSE;
        case STMT_RETURN:
            return fn_may_call_expr(stmt->data.return_stmt.value);
        case STMT_BREAK:
            return fn_may_call_expr(stmt->data.break_stmt.value);
        case STMT_DEFER:
        case STMT_ERRDEFER:
            return fn_may_call_stmt(stmt->data.defer_stmt.deferred_stmt);
        default:
            return BOOL_FALSE;
    }
}

/* --------------------------------------------------------------------------
 * Function and translation unit emission
 * -------------------------------------------------------------------------- */

static void emit_function(PowerPcEmitter *emitter, Declaration *decl) {
    ParameterDecl *param;
    int32_t_c89 total_frame;
    bool_c89 export_symbol;
    bool_c89 is_leaf = BOOL_FALSE;
    int num_alloc_regs = 0;
    int num_alloc_fprs = 0;
    int fpr_save_base = 0;
    int reg_i;
    StringSlice ename = decl->emitted_name;

    if (decl->data.function.body == NULL || decl->data.function.has_comptime_params) {
        return;
    }

    if (emitter->enable_regalloc) {
        is_leaf = (!fn_may_call_stmt(decl->data.function.body) &&
                   !type_needs_helper_bl(decl->resolved_symbol->type->data.function.return_type))
                      ? BOOL_TRUE : BOOL_FALSE;
        for (param = decl->data.function.first_param; param != NULL; param = param->next) {
            if (param->resolved_symbol != NULL && type_needs_helper_bl(param->resolved_symbol->type)) {
                is_leaf = BOOL_FALSE;
            }
        }
        mark_addr_taken_stmt(decl->data.function.body);
        for (param = decl->data.function.first_param; param != NULL; param = param->next) {
            if (num_alloc_regs < 17 && sym_is_regalloc_eligible(param->resolved_symbol)) {
                param->resolved_symbol->allocated_reg = 14 + num_alloc_regs;
                num_alloc_regs += 1;
            } else if (num_alloc_regs + 2 <= 17 && sym_is_slice_regalloc_eligible(param->resolved_symbol)) {
                param->resolved_symbol->allocated_reg = 14 + num_alloc_regs;
                param->resolved_symbol->allocated_reg2 = 15 + num_alloc_regs;
                num_alloc_regs += 2;
            } else if (num_alloc_fprs < 10 && sym_is_fpr_alloc_eligible(param->resolved_symbol) &&
                       param->resolved_symbol->param_index < 13U) {
                param->resolved_symbol->allocated_fpr = 14 + num_alloc_fprs;
                num_alloc_fprs += 1;
            }
        }
        assign_regalloc_locals_stmt(decl->data.function.body, &num_alloc_regs, &num_alloc_fprs);
    }

    fpr_save_base = -((4 + num_alloc_regs * 4 + 7) & ~7) - 8;

    export_symbol = (decl->linkage == LINKAGE_EXPORT) ||
                    (decl->is_public && string_slice_equals_cstr(ename, "main"));

    emitter->current_return_type = decl->resolved_symbol->type->data.function.return_type;
    total_frame = AIX_LOCAL_BASE_OFFSET +
                  decl->data.function.local_frame_bytes +
                  TEMP_STACK_BYTES +
                  (type_uses_sret(emitter->current_return_type)
                       ? (int32_t_c89)emitter->current_return_type->size_bytes
                       : 0) +
                  (num_alloc_regs * 4) + (num_alloc_fprs * 8) + 24;
    total_frame = (total_frame + 15) & ~15;

    emitter->current_sret_slot_offset = decl->data.function.sret_slot_offset;
    emitter->pending_call_sret_frame_offset = -1;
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

    if (!is_leaf) {
        fprintf(emitter->output, "    mflr 0\n");
        fprintf(emitter->output, "    stw 0, 8(1)\n");
    }
    fprintf(emitter->output, "    stw 31, -4(1)\n");
    for (reg_i = 0; reg_i < num_alloc_regs; reg_i += 1) {
        fprintf(emitter->output, "    stw %d, %d(1)\n", 14 + reg_i, -8 - (reg_i * 4));
    }
    for (reg_i = 0; reg_i < num_alloc_fprs; reg_i += 1) {
        fprintf(emitter->output, "    stfd %d, %d(1)\n", 14 + reg_i, fpr_save_base - (reg_i * 8));
    }
    if (total_frame <= 32767) {
        fprintf(emitter->output, "    stwu 1, %ld(1)\n", (long)(-total_frame));
    } else {
        emit_load_immediate(emitter, 12, -total_frame);
        fprintf(emitter->output, "    stwux 1, 1, 12\n");
    }
    fprintf(emitter->output, "    mr 31, 1\n");
    fprintf(emitter->output, "# temp_base=%ld\n", (long)emitter->temp_base_offset);

    if (emitter->current_sret_slot_offset >= 0) {
        int32_t_c89 sret_off = AIX_LOCAL_BASE_OFFSET + emitter->current_sret_slot_offset;
        emit_fp_store_word(emitter, 3, sret_off);
    }

    for (param = decl->data.function.first_param; param != NULL; param = param->next) {
        SymbolEntry *psym = param->resolved_symbol;
        if (psym == NULL) {
            continue;
        }
        {
            int32_t_c89 dst_off = AIX_LOCAL_BASE_OFFSET + psym->stack_offset;
            uint32_t_c89 idx = psym->param_index;
            if (psym->allocated_reg2 >= 15) {
                if (idx < 8U) {
                    fprintf(emitter->output, "    mr %d, %u\n", (int)psym->allocated_reg, (unsigned int)(3U + idx));
                } else {
                    int32_t_c89 src_off = total_frame + AIX_CALLER_STACK_ARG_OFFSET + (int32_t_c89)((idx - 8U) * 4U);
                    emit_fp_load_word(emitter, (int)psym->allocated_reg, src_off);
                }
                if (idx + 1U < 8U) {
                    fprintf(emitter->output, "    mr %d, %u\n", (int)psym->allocated_reg2, (unsigned int)(4U + idx));
                } else {
                    int32_t_c89 src_off = total_frame + AIX_CALLER_STACK_ARG_OFFSET + (int32_t_c89)((idx + 1U - 8U) * 4U);
                    emit_fp_load_word(emitter, (int)psym->allocated_reg2, src_off);
                }
                continue;
            }
            if (psym->allocated_reg >= 14) {
                if (idx < 8U) {
                    fprintf(emitter->output, "    mr %d, %u\n", (int)psym->allocated_reg, (unsigned int)(3U + idx));
                } else {
                    int32_t_c89 src_off = total_frame + AIX_CALLER_STACK_ARG_OFFSET + (int32_t_c89)((idx - 8U) * 4U);
                    emit_fp_load_word(emitter, (int)psym->allocated_reg, src_off);
                }
                continue;
            }
            if (psym->allocated_fpr >= 14) {
                fprintf(emitter->output, "    fmr %d, %u\n", (int)psym->allocated_fpr, (unsigned int)(1U + idx));
                continue;
            }
            if (type_is_float(psym->type)) {
                if (!type_is_f16(psym->type) && !type_is_f80(psym->type) && !type_is_f128(psym->type)) {
                    fprintf(emitter->output, "    %s %u, %ld(31)\n",
                            type_is_f32(psym->type) ? "stfs" : "stfd",
                            (unsigned int)(1U + idx), (long)dst_off);
                }
            } else if (type_is_multiword_aggregate(psym->type)) {
                uint32_t_c89 nwords = (psym->type->size_bytes + 3U) / 4U;
                uint32_t_c89 w;
                for (w = 0U; w < nwords; w += 1U) {
                    if (idx + w < 8U) {
                        emit_fp_store_word(emitter, (int)(3U + idx + w), dst_off + (int32_t_c89)(w * 4U));
                    } else {
                        int32_t_c89 src_off = total_frame + AIX_CALLER_STACK_ARG_OFFSET +
                                              (int32_t_c89)((idx + w - 8U) * 4U);
                        emit_fp_load_word(emitter, 0, src_off);
                        emit_fp_store_word(emitter, 0, dst_off + (int32_t_c89)(w * 4U));
                    }
                }
            } else if (type_is_two_word(psym->type)) {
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

    /* Second pass for soft-float parameters (f16, f80, f128) after GPRs are saved */
    for (param = decl->data.function.first_param; param != NULL; param = param->next) {
        SymbolEntry *psym = param->resolved_symbol;
        if (psym != NULL && (type_is_f16(psym->type) || type_is_f80(psym->type) || type_is_f128(psym->type))) {
            int32_t_c89 dst_off = AIX_LOCAL_BASE_OFFSET + psym->stack_offset;
            uint32_t_c89 idx = psym->param_index;
            if (idx > 0U) {
                fprintf(emitter->output, "    fmr 1, %u\n", (unsigned int)(1U + idx));
            }
            emit_store_to_addr_reg(emitter, 1, 31, dst_off, psym->type);
        }
    }

    emit_statement(emitter, decl->data.function.body);

    if (decl->kind == DECL_TEST ||
        (emitter->current_return_type != NULL &&
         emitter->current_return_type->kind == SEM_TYPE_ERROR_UNION &&
         emitter->current_return_type->data.error_union.payload_type->kind == SEM_TYPE_VOID)) {
        fprintf(emitter->output, "    li 3, 0\n");
        fprintf(emitter->output, "    li 4, 0\n");
    } else if (string_slice_equals_cstr(ename, "main") &&
               emitter->current_return_type != NULL &&
               emitter->current_return_type->kind == SEM_TYPE_VOID) {
        fprintf(emitter->output, "    li 3, 0\n");
    }

    fprintf(emitter->output, "L_%lu:\n", (unsigned long)emitter->epilogue_label);
    if (total_frame <= 32767) {
        fprintf(emitter->output, "    addi 1, 1, %ld\n", (long)total_frame);
    } else {
        emit_load_immediate(emitter, 12, total_frame);
        fprintf(emitter->output, "    add 1, 1, 12\n");
    }
    if (!is_leaf) {
        fprintf(emitter->output, "    lwz 0, 8(1)\n");
    }
    for (reg_i = 0; reg_i < num_alloc_regs; reg_i += 1) {
        fprintf(emitter->output, "    lwz %d, %d(1)\n", 14 + reg_i, -8 - (reg_i * 4));
    }
    for (reg_i = 0; reg_i < num_alloc_fprs; reg_i += 1) {
        fprintf(emitter->output, "    lfd %d, %d(1)\n", 14 + reg_i, fpr_save_base - (reg_i * 8));
    }
    fprintf(emitter->output, "    lwz 31, -4(1)\n");
    if (!is_leaf) {
        fprintf(emitter->output, "    mtlr 0\n");
    }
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

static void mark_decl_reachable_by_symbol(TranslationUnit *unit, SymbolEntry *sym, bool_c89 *out_added) {
    Declaration *d;
    if (sym == NULL || sym->kind != SYMBOL_FUNCTION) {
        return;
    }
    for (d = unit->first_decl; d != NULL; d = d->next) {
        if (d->kind == DECL_FUNCTION && !d->is_reachable &&
            (d->resolved_symbol == sym ||
             (sym->emitted_name.length > 0U && string_slice_equals(d->emitted_name, sym->emitted_name)))) {
            d->is_reachable = BOOL_TRUE;
            *out_added = BOOL_TRUE;
        }
    }
}

static void mark_reachable_in_stmt(TranslationUnit *unit, Statement *stmt, bool_c89 *out_added);

static void mark_reachable_in_expr(TranslationUnit *unit, Expression *expr, bool_c89 *out_added) {
    if (expr == NULL) {
        return;
    }
    switch (expr->kind) {
        case EXPR_IDENTIFIER:
            mark_decl_reachable_by_symbol(unit, expr->data.identifier.resolved_symbol, out_added);
            break;
        case EXPR_UNARY:
        case EXPR_COMPTIME:
            mark_reachable_in_expr(unit, expr->data.unary.operand, out_added);
            break;
        case EXPR_BINARY:
            mark_reachable_in_expr(unit, expr->data.binary.left, out_added);
            mark_reachable_in_expr(unit, expr->data.binary.right, out_added);
            break;
        case EXPR_CALL: {
            ExpressionListItem *arg;
            mark_decl_reachable_by_symbol(unit, expr->data.call.resolved_method, out_added);
            mark_reachable_in_expr(unit, expr->data.call.callee, out_added);
            mark_reachable_in_expr(unit, expr->data.call.method_receiver, out_added);
            for (arg = expr->data.call.first_arg; arg != NULL; arg = arg->next) {
                mark_reachable_in_expr(unit, arg->expression, out_added);
            }
            break;
        }
        case EXPR_BUILTIN_CALL: {
            ExpressionListItem *arg;
            for (arg = expr->data.builtin_call.first_arg; arg != NULL; arg = arg->next) {
                mark_reachable_in_expr(unit, arg->expression, out_added);
            }
            break;
        }
        case EXPR_INDEX:
            mark_reachable_in_expr(unit, expr->data.index_access.base, out_added);
            mark_reachable_in_expr(unit, expr->data.index_access.index, out_added);
            break;
        case EXPR_SLICE:
            mark_reachable_in_expr(unit, expr->data.slice_expr.base, out_added);
            mark_reachable_in_expr(unit, expr->data.slice_expr.start_expr, out_added);
            mark_reachable_in_expr(unit, expr->data.slice_expr.end_expr, out_added);
            break;
        case EXPR_FIELD_ACCESS:
            mark_decl_reachable_by_symbol(unit, expr->data.field_access.resolved_method, out_added);
            mark_reachable_in_expr(unit, expr->data.field_access.base, out_added);
            break;
        case EXPR_DEREFERENCE:
            mark_reachable_in_expr(unit, expr->data.dereference.operand, out_added);
            break;
        case EXPR_UNWRAP_OPTIONAL:
            mark_reachable_in_expr(unit, expr->data.unwrap_optional.operand, out_added);
            break;
        case EXPR_ORELSE:
            mark_reachable_in_expr(unit, expr->data.orelse_expr.left, out_added);
            mark_reachable_in_expr(unit, expr->data.orelse_expr.right, out_added);
            mark_reachable_in_stmt(unit, expr->data.orelse_expr.fallback_stmt, out_added);
            break;
        case EXPR_TRY:
            mark_reachable_in_expr(unit, expr->data.try_expr.operand, out_added);
            break;
        case EXPR_CATCH:
            mark_reachable_in_expr(unit, expr->data.catch_expr.left, out_added);
            mark_reachable_in_expr(unit, expr->data.catch_expr.fallback_expr, out_added);
            mark_reachable_in_stmt(unit, expr->data.catch_expr.fallback_stmt, out_added);
            break;
        case EXPR_IF:
            mark_reachable_in_expr(unit, expr->data.if_expr.condition, out_added);
            mark_reachable_in_expr(unit, expr->data.if_expr.then_expr, out_added);
            mark_reachable_in_expr(unit, expr->data.if_expr.else_expr, out_added);
            break;
        case EXPR_SWITCH: {
            SwitchProng *p;
            mark_reachable_in_expr(unit, expr->data.switch_expr.subject, out_added);
            for (p = expr->data.switch_expr.first_prong; p != NULL; p = p->next) {
                SwitchCaseItem *c;
                for (c = p->first_case; c != NULL; c = c->next) {
                    mark_reachable_in_expr(unit, c->low_expr, out_added);
                    mark_reachable_in_expr(unit, c->high_expr, out_added);
                }
                mark_reachable_in_expr(unit, p->result_expr, out_added);
                mark_reachable_in_stmt(unit, p->result_stmt, out_added);
            }
            break;
        }
        case EXPR_LABELED_BLOCK:
            mark_reachable_in_stmt(unit, expr->data.labeled_block.body, out_added);
            break;
        case EXPR_STRUCT_INITIALIZER: {
            FieldInitializer *fi;
            for (fi = expr->data.struct_init.first_field; fi != NULL; fi = fi->next) {
                mark_reachable_in_expr(unit, fi->value, out_added);
            }
            break;
        }
        case EXPR_ARRAY_INITIALIZER: {
            ExpressionListItem *item;
            for (item = expr->data.array_init.first_elem; item != NULL; item = item->next) {
                mark_reachable_in_expr(unit, item->expression, out_added);
            }
            break;
        }
        case EXPR_INLINE_ASM: {
            AsmOperand *op;
            for (op = expr->data.inline_asm.first_input; op != NULL; op = op->next) {
                mark_reachable_in_expr(unit, op->operand_expr, out_added);
            }
            for (op = expr->data.inline_asm.first_output; op != NULL; op = op->next) {
                mark_reachable_in_expr(unit, op->operand_expr, out_added);
            }
            break;
        }
        default:
            break;
    }
}

static void mark_reachable_in_stmt(TranslationUnit *unit, Statement *stmt, bool_c89 *out_added) {
    if (stmt == NULL) {
        return;
    }
    switch (stmt->kind) {
        case STMT_BLOCK: {
            Statement *s;
            for (s = stmt->data.block.first_stmt; s != NULL; s = s->next) {
                mark_reachable_in_stmt(unit, s, out_added);
            }
            break;
        }
        case STMT_VARIABLE_DECL:
            mark_reachable_in_expr(unit, stmt->data.var_decl.initializer, out_added);
            break;
        case STMT_ASSIGNMENT:
            mark_reachable_in_expr(unit, stmt->data.assignment.target, out_added);
            mark_reachable_in_expr(unit, stmt->data.assignment.value, out_added);
            break;
        case STMT_EXPRESSION:
            mark_reachable_in_expr(unit, stmt->data.expr_stmt.expression, out_added);
            break;
        case STMT_IF:
            mark_reachable_in_expr(unit, stmt->data.if_stmt.condition, out_added);
            mark_reachable_in_stmt(unit, stmt->data.if_stmt.then_branch, out_added);
            mark_reachable_in_stmt(unit, stmt->data.if_stmt.else_branch, out_added);
            break;
        case STMT_WHILE:
            if (stmt->data.while_stmt.unrolled_block != NULL) {
                mark_reachable_in_stmt(unit, stmt->data.while_stmt.unrolled_block, out_added);
            } else {
                mark_reachable_in_expr(unit, stmt->data.while_stmt.condition, out_added);
                mark_reachable_in_stmt(unit, stmt->data.while_stmt.continue_stmt, out_added);
                mark_reachable_in_stmt(unit, stmt->data.while_stmt.body, out_added);
            }
            break;
        case STMT_FOR:
            if (stmt->data.for_stmt.unrolled_block != NULL) {
                mark_reachable_in_stmt(unit, stmt->data.for_stmt.unrolled_block, out_added);
            } else {
                mark_reachable_in_expr(unit, stmt->data.for_stmt.iterable, out_added);
                mark_reachable_in_expr(unit, stmt->data.for_stmt.range_end, out_added);
                mark_reachable_in_expr(unit, stmt->data.for_stmt.index_start, out_added);
                mark_reachable_in_stmt(unit, stmt->data.for_stmt.body, out_added);
            }
            break;
        case STMT_RETURN:
            mark_reachable_in_expr(unit, stmt->data.return_stmt.value, out_added);
            break;
        case STMT_BREAK:
            mark_reachable_in_expr(unit, stmt->data.break_stmt.value, out_added);
            break;
        case STMT_DEFER:
        case STMT_ERRDEFER:
            mark_reachable_in_stmt(unit, stmt->data.defer_stmt.deferred_stmt, out_added);
            break;
        default:
            break;
    }
}

static void compute_reachable_declarations(TranslationUnit *unit, bool_c89 emit_test_runner) {
    Declaration *decl;
    bool_c89 has_entry_root = BOOL_FALSE;
    bool_c89 changed = BOOL_TRUE;

    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        decl->is_reachable = BOOL_FALSE;
        if (decl->kind == DECL_FUNCTION && decl->linkage == LINKAGE_EXPORT) {
            decl->is_reachable = BOOL_TRUE;
            has_entry_root = BOOL_TRUE;
        } else if (!emit_test_runner && decl->kind == DECL_FUNCTION &&
                   string_slice_equals_cstr(decl->emitted_name, "main")) {
            decl->is_reachable = BOOL_TRUE;
            has_entry_root = BOOL_TRUE;
        } else if (emit_test_runner && decl->kind == DECL_TEST) {
            decl->is_reachable = BOOL_TRUE;
            has_entry_root = BOOL_TRUE;
        }
    }

    if (!has_entry_root) {
        for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
            if (decl->kind == DECL_FUNCTION) {
                decl->is_reachable = BOOL_TRUE;
            }
        }
        return;
    }

    while (changed) {
        changed = BOOL_FALSE;
        for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
            if (decl->is_reachable &&
                (decl->kind == DECL_FUNCTION || decl->kind == DECL_TEST) &&
                !decl->data.function.has_comptime_params &&
                decl->data.function.body != NULL) {
                mark_reachable_in_stmt(unit, decl->data.function.body, &changed);
            }
        }
    }
}

void powerpc_emitter_emit_unit(PowerPcEmitter *emitter,
                               TranslationUnit *unit) {
    Declaration *decl;
    StringPoolEntry *str_entry;
    FloatPoolEntry *flt_entry;
    FunctionTocEntry *fn_toc;

    compute_reachable_declarations(unit, emitter->emit_test_runner);

    fprintf(emitter->output, "    .file \"%s\"\n",
            unit->file_path != NULL ? unit->file_path : "input.zig");
    fprintf(emitter->output, "    .machine \"604\"\n\n");

    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_FUNCTION && decl->linkage == LINKAGE_EXTERN) {
            fprintf(emitter->output, "    .extern .%.*s\n",
                    (int)decl->emitted_name.length, decl->emitted_name.data);
        }
    }
    fprintf(emitter->output, "\n");

    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        if ((decl->kind == DECL_FUNCTION || (emitter->emit_test_runner && decl->kind == DECL_TEST)) &&
            decl->is_reachable &&
            !decl->data.function.has_comptime_params &&
            decl->data.function.body != NULL) {
            if (emitter->emit_test_runner && decl->kind == DECL_FUNCTION &&
                string_slice_equals_cstr(decl->emitted_name, "main")) {
                continue;
            }
            emit_function(emitter, decl);
        }
    }

    if (emitter->emit_test_runner) {
        uint32_t_c89 lbl_fail = allocate_label(emitter);
        fprintf(emitter->output, "    .globl main\n");
        fprintf(emitter->output, "    .globl .main\n");
        fprintf(emitter->output, "    .csect main[DS]\n");
        fprintf(emitter->output, "main:\n");
        fprintf(emitter->output, "    .long .main, TOC[tc0], 0\n\n");
        fprintf(emitter->output, "    .csect .text[PR]\n");
        fprintf(emitter->output, "    .align 2\n");
        fprintf(emitter->output, ".main:\n");
        fprintf(emitter->output, "    mflr 0\n");
        fprintf(emitter->output, "    stw 0, 8(1)\n");
        fprintf(emitter->output, "    stwu 1, -64(1)\n");
        {
            uint32_t_c89 test_idx = 0U;
            for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
                if (decl->kind == DECL_TEST) {
                    test_idx += 1U;
                    fprintf(emitter->output, "    bl .%.*s\n",
                            (int)decl->emitted_name.length, decl->emitted_name.data);
                    fprintf(emitter->output, "    nop\n");
                    fprintf(emitter->output, "    li 3, %lu\n", (unsigned long)test_idx);
                    fprintf(emitter->output, "    cmpwi 0, 4, 0\n");
                    fprintf(emitter->output, "    bne L_%lu\n", (unsigned long)lbl_fail);
                }
            }
        }
        fprintf(emitter->output, "    li 3, 0\n");
        fprintf(emitter->output, "    addi 1, 1, 64\n");
        fprintf(emitter->output, "    lwz 0, 8(1)\n");
        fprintf(emitter->output, "    mtlr 0\n");
        fprintf(emitter->output, "    blr\n");
        fprintf(emitter->output, "L_%lu:\n", (unsigned long)lbl_fail);
        fprintf(emitter->output, "    addi 1, 1, 64\n");
        fprintf(emitter->output, "    lwz 0, 8(1)\n");
        fprintf(emitter->output, "    mtlr 0\n");
        fprintf(emitter->output, "    blr\n\n");
    }

    if (emitter->uses_int128_mul) {
        /* Leaf 128-bit multiply: r3=dst, r4=a, r5=b (big-endian 4 words) */
        fprintf(emitter->output, "    .csect .text[PR]\n");
        fprintf(emitter->output, "    .align 2\n");
        fprintf(emitter->output, ".__zig_mul128:\n");
        fprintf(emitter->output, "    lwz 10, 12(4)\n    lwz 11, 12(5)\n");
        fprintf(emitter->output, "    mullw 6, 10, 11\n    mulhwu 7, 10, 11\n");
        fprintf(emitter->output, "    li 8, 0\n    li 9, 0\n");
        fprintf(emitter->output, "    lwz 11, 8(5)\n");
        fprintf(emitter->output, "    mullw 0, 10, 11\n    mulhwu 12, 10, 11\n");
        fprintf(emitter->output, "    addc 7, 7, 0\n    adde 8, 8, 12\n    addze 9, 9\n");
        fprintf(emitter->output, "    lwz 10, 8(4)\n    lwz 11, 12(5)\n");
        fprintf(emitter->output, "    mullw 0, 10, 11\n    mulhwu 12, 10, 11\n");
        fprintf(emitter->output, "    addc 7, 7, 0\n    adde 8, 8, 12\n    addze 9, 9\n");
        fprintf(emitter->output, "    lwz 10, 12(4)\n    lwz 11, 4(5)\n");
        fprintf(emitter->output, "    mullw 0, 10, 11\n    mulhwu 12, 10, 11\n");
        fprintf(emitter->output, "    addc 8, 8, 0\n    adde 9, 9, 12\n");
        fprintf(emitter->output, "    lwz 10, 8(4)\n    lwz 11, 8(5)\n");
        fprintf(emitter->output, "    mullw 0, 10, 11\n    mulhwu 12, 10, 11\n");
        fprintf(emitter->output, "    addc 8, 8, 0\n    adde 9, 9, 12\n");
        fprintf(emitter->output, "    lwz 10, 4(4)\n    lwz 11, 12(5)\n");
        fprintf(emitter->output, "    mullw 0, 10, 11\n    mulhwu 12, 10, 11\n");
        fprintf(emitter->output, "    addc 8, 8, 0\n    adde 9, 9, 12\n");
        fprintf(emitter->output, "    lwz 10, 12(4)\n    lwz 11, 0(5)\n    mullw 0, 10, 11\n    add 9, 9, 0\n");
        fprintf(emitter->output, "    lwz 10, 8(4)\n    lwz 11, 4(5)\n    mullw 0, 10, 11\n    add 9, 9, 0\n");
        fprintf(emitter->output, "    lwz 10, 4(4)\n    lwz 11, 8(5)\n    mullw 0, 10, 11\n    add 9, 9, 0\n");
        fprintf(emitter->output, "    lwz 10, 0(4)\n    lwz 11, 12(5)\n    mullw 0, 10, 11\n    add 9, 9, 0\n");
        fprintf(emitter->output, "    stw 9, 0(3)\n    stw 8, 4(3)\n    stw 7, 8(3)\n    stw 6, 12(3)\n");
        fprintf(emitter->output, "    blr\n\n");
    }

    if (emitter->uses_int128_div) {
        /* 128-bit div/rem: r3=dst, r4=a, r5=b, r6=mode (0=udiv,1=urem,2=sdiv,3=srem) */
        fprintf(emitter->output, "    .csect .text[PR]\n");
        fprintf(emitter->output, "    .align 2\n");
        fprintf(emitter->output, ".__zig_divmod128:\n");
        fprintf(emitter->output, "    stwu 1, -128(1)\n");
        fprintf(emitter->output, "    stw 3, 24(1)\n    stw 6, 28(1)\n");
        fprintf(emitter->output, "    stw 14, 32(1)\n    stw 15, 36(1)\n    stw 16, 40(1)\n    stw 17, 44(1)\n");
        fprintf(emitter->output, "    stw 18, 48(1)\n    stw 19, 52(1)\n    stw 20, 56(1)\n    stw 21, 60(1)\n");
        fprintf(emitter->output, "    stw 22, 64(1)\n    stw 23, 68(1)\n    stw 24, 72(1)\n    stw 25, 76(1)\n");
        fprintf(emitter->output, "    lwz 14, 0(4)\n    lwz 15, 4(4)\n    lwz 16, 8(4)\n    lwz 17, 12(4)\n");
        fprintf(emitter->output, "    lwz 18, 0(5)\n    lwz 19, 4(5)\n    lwz 20, 8(5)\n    lwz 21, 12(5)\n");
        fprintf(emitter->output, "    li 22, 0\n    li 23, 0\n    li 24, 0\n    li 25, 0\n");
        fprintf(emitter->output, "    li 7, 0\n    li 8, 0\n");
        fprintf(emitter->output, "    cmpwi 0, 6, 2\n    blt L_div128_unsigned\n");
        fprintf(emitter->output, "    cmpwi 0, 14, 0\n    bge L_div128_apos\n");
        fprintf(emitter->output, "    subfic 17, 17, 0\n    subfze 16, 16\n    subfze 15, 15\n    subfze 14, 14\n");
        fprintf(emitter->output, "    xori 7, 7, 1\n    li 8, 1\n");
        fprintf(emitter->output, "L_div128_apos:\n");
        fprintf(emitter->output, "    cmpwi 0, 18, 0\n    bge L_div128_unsigned\n");
        fprintf(emitter->output, "    subfic 21, 21, 0\n    subfze 20, 20\n    subfze 19, 19\n    subfze 18, 18\n");
        fprintf(emitter->output, "    xori 7, 7, 1\n");
        fprintf(emitter->output, "L_div128_unsigned:\n");
        fprintf(emitter->output, "    li 0, 128\n    mtctr 0\n");
        fprintf(emitter->output, "L_div128_loop:\n");
        fprintf(emitter->output, "    addc 17, 17, 17\n    adde 16, 16, 16\n    adde 15, 15, 15\n    adde 14, 14, 14\n");
        fprintf(emitter->output, "    adde 25, 25, 25\n    adde 24, 24, 24\n    adde 23, 23, 23\n    adde 22, 22, 22\n");
        fprintf(emitter->output, "    subfc 12, 21, 25\n    subfe 11, 20, 24\n    subfe 10, 19, 23\n    subfe 9, 18, 22\n");
        fprintf(emitter->output, "    li 0, 0\n    addze 0, 0\n    cmpwi 0, 0, 0\n    beq L_div128_next\n");
        fprintf(emitter->output, "    mr 22, 9\n    mr 23, 10\n    mr 24, 11\n    mr 25, 12\n");
        fprintf(emitter->output, "    ori 17, 17, 1\n");
        fprintf(emitter->output, "L_div128_next:\n");
        fprintf(emitter->output, "    bdnz L_div128_loop\n");
        fprintf(emitter->output, "    lwz 3, 24(1)\n    lwz 6, 28(1)\n");
        fprintf(emitter->output, "    andi. 0, 6, 1\n    bne L_div128_ret_rem\n");
        fprintf(emitter->output, "    cmpwi 0, 7, 0\n    beq L_div128_store_q\n");
        fprintf(emitter->output, "    subfic 17, 17, 0\n    subfze 16, 16\n    subfze 15, 15\n    subfze 14, 14\n");
        fprintf(emitter->output, "L_div128_store_q:\n");
        fprintf(emitter->output, "    stw 14, 0(3)\n    stw 15, 4(3)\n    stw 16, 8(3)\n    stw 17, 12(3)\n");
        fprintf(emitter->output, "    b L_div128_done\n");
        fprintf(emitter->output, "L_div128_ret_rem:\n");
        fprintf(emitter->output, "    cmpwi 0, 8, 0\n    beq L_div128_store_r\n");
        fprintf(emitter->output, "    subfic 25, 25, 0\n    subfze 24, 24\n    subfze 23, 23\n    subfze 22, 22\n");
        fprintf(emitter->output, "L_div128_store_r:\n");
        fprintf(emitter->output, "    stw 22, 0(3)\n    stw 23, 4(3)\n    stw 24, 8(3)\n    stw 25, 12(3)\n");
        fprintf(emitter->output, "L_div128_done:\n");
        fprintf(emitter->output, "    lwz 14, 32(1)\n    lwz 15, 36(1)\n    lwz 16, 40(1)\n    lwz 17, 44(1)\n");
        fprintf(emitter->output, "    lwz 18, 48(1)\n    lwz 19, 52(1)\n    lwz 20, 56(1)\n    lwz 21, 60(1)\n");
        fprintf(emitter->output, "    lwz 22, 64(1)\n    lwz 23, 68(1)\n    lwz 24, 72(1)\n    lwz 25, 76(1)\n");
        fprintf(emitter->output, "    addi 1, 1, 128\n    blr\n\n");
    }

    if (emitter->uses_f16_helpers) {
        /* IEEE-754 binary16 (r3) -> binary32 (f1) */
        fprintf(emitter->output, "    .csect .text[PR]\n");
        fprintf(emitter->output, "    .align 2\n");
        fprintf(emitter->output, ".__zig_f16_to_f32:\n");
        fprintf(emitter->output, "    stwu 1, -32(1)\n");
        fprintf(emitter->output, "    rlwinm 4, 3, 16, 0, 0\n");      /* sign << 16 */
        fprintf(emitter->output, "    rlwinm 5, 3, 22, 27, 31\n");    /* exp = (h >> 10) & 31 */
        fprintf(emitter->output, "    andi. 6, 3, 1023\n");           /* mant = h & 1023 */
        fprintf(emitter->output, "    cmpwi 0, 5, 0\n");
        fprintf(emitter->output, "    bne L_f16_not_zero\n");
        fprintf(emitter->output, "    cmpwi 0, 6, 0\n");
        fprintf(emitter->output, "    bne L_f16_subnorm\n");
        fprintf(emitter->output, "    mr 3, 4\n");
        fprintf(emitter->output, "    b L_f16_load\n");
        fprintf(emitter->output, "L_f16_subnorm:\n");
        fprintf(emitter->output, "    li 5, 113\n");
        fprintf(emitter->output, "L_f16_sub_loop:\n");
        fprintf(emitter->output, "    rlwinm 6, 6, 1, 0, 30\n");
        fprintf(emitter->output, "    addi 5, 5, -1\n");
        fprintf(emitter->output, "    andi. 0, 6, 1024\n");
        fprintf(emitter->output, "    beq L_f16_sub_loop\n");
        fprintf(emitter->output, "    andi. 6, 6, 1023\n");
        fprintf(emitter->output, "    rlwinm 5, 5, 23, 1, 8\n");
        fprintf(emitter->output, "    rlwinm 6, 6, 13, 9, 18\n");
        fprintf(emitter->output, "    or 3, 4, 5\n");
        fprintf(emitter->output, "    or 3, 3, 6\n");
        fprintf(emitter->output, "    b L_f16_load\n");
        fprintf(emitter->output, "L_f16_not_zero:\n");
        fprintf(emitter->output, "    cmpwi 0, 5, 31\n");
        fprintf(emitter->output, "    bne L_f16_norm\n");
        fprintf(emitter->output, "    lis 5, 32640\n");               /* 0x7F800000 */
        fprintf(emitter->output, "    rlwinm 6, 6, 13, 9, 18\n");
        fprintf(emitter->output, "    or 3, 4, 5\n");
        fprintf(emitter->output, "    or 3, 3, 6\n");
        fprintf(emitter->output, "    b L_f16_load\n");
        fprintf(emitter->output, "L_f16_norm:\n");
        fprintf(emitter->output, "    addi 5, 5, 112\n");
        fprintf(emitter->output, "    rlwinm 5, 5, 23, 1, 8\n");
        fprintf(emitter->output, "    rlwinm 6, 6, 13, 9, 18\n");
        fprintf(emitter->output, "    or 3, 4, 5\n");
        fprintf(emitter->output, "    or 3, 3, 6\n");
        fprintf(emitter->output, "L_f16_load:\n");
        fprintf(emitter->output, "    stw 3, 24(1)\n");
        fprintf(emitter->output, "    lfs 1, 24(1)\n");
        fprintf(emitter->output, "    addi 1, 1, 32\n");
        fprintf(emitter->output, "    blr\n\n");

        /* IEEE-754 binary32 (f1) -> binary16 (r3) */
        fprintf(emitter->output, "    .csect .text[PR]\n");
        fprintf(emitter->output, "    .align 2\n");
        fprintf(emitter->output, ".__zig_f32_to_f16:\n");
        fprintf(emitter->output, "    stwu 1, -32(1)\n");
        fprintf(emitter->output, "    stfs 1, 24(1)\n");
        fprintf(emitter->output, "    lwz 3, 24(1)\n");
        fprintf(emitter->output, "    addi 1, 1, 32\n");
        fprintf(emitter->output, "    rlwinm 4, 3, 16, 16, 16\n");    /* sign -> bit 15 */
        fprintf(emitter->output, "    rlwinm 5, 3, 9, 24, 31\n");     /* exp8 */
        fprintf(emitter->output, "    addi 5, 5, -112\n");            /* exp5 */
        fprintf(emitter->output, "    rlwinm 6, 3, 19, 22, 31\n");    /* mant10 */
        fprintf(emitter->output, "    cmpwi 0, 5, 0\n");
        fprintf(emitter->output, "    bgt L_f32_to_f16_pos\n");
        fprintf(emitter->output, "    mr 3, 4\n");
        fprintf(emitter->output, "    blr\n");
        fprintf(emitter->output, "L_f32_to_f16_pos:\n");
        fprintf(emitter->output, "    cmpwi 0, 5, 31\n");
        fprintf(emitter->output, "    blt L_f32_to_f16_norm\n");
        fprintf(emitter->output, "    ori 3, 4, 31744\n");            /* 0x7C00 */
        fprintf(emitter->output, "    blr\n");
        fprintf(emitter->output, "L_f32_to_f16_norm:\n");
        fprintf(emitter->output, "    rlwinm 5, 5, 10, 17, 21\n");
        fprintf(emitter->output, "    or 3, 4, 5\n");
        fprintf(emitter->output, "    or 3, 3, 6\n");
        fprintf(emitter->output, "    blr\n\n");
    }

    if (emitter->uses_f80_helpers) {
        /* IEEE-754 80-bit extended (r3, r4, r5) -> binary64 (f1) */
        fprintf(emitter->output, "    .csect .text[PR]\n");
        fprintf(emitter->output, "    .align 2\n");
        fprintf(emitter->output, ".__zig_f80_to_f64:\n");
        fprintf(emitter->output, "    stwu 1, -32(1)\n");
        fprintf(emitter->output, "    rlwinm 7, 3, 0, 0, 0\n");       /* sign */
        fprintf(emitter->output, "    rlwinm 8, 3, 16, 17, 31\n");     /* exp15 */
        fprintf(emitter->output, "    cmpwi 0, 8, 0\n");
        fprintf(emitter->output, "    bne L_f80_not_zero\n");
        fprintf(emitter->output, "    li 8, 0\n");
        fprintf(emitter->output, "    b L_f80_load\n");
        fprintf(emitter->output, "L_f80_not_zero:\n");
        fprintf(emitter->output, "    rlwinm 11, 3, 16, 0, 15\n");     /* m_hi top 16 */
        fprintf(emitter->output, "    rlwinm 12, 4, 16, 16, 31\n");    /* m_hi bot 16 */
        fprintf(emitter->output, "    or 11, 11, 12\n");
        fprintf(emitter->output, "    rlwinm 12, 4, 16, 0, 15\n");     /* m_lo top 16 */
        fprintf(emitter->output, "    rlwinm 6, 5, 0, 16, 31\n");      /* m_lo bot 16 */
        fprintf(emitter->output, "    or 12, 12, 6\n");
        fprintf(emitter->output, "    cmpwi 0, 8, 32767\n");
        fprintf(emitter->output, "    bne L_f80_norm\n");
        fprintf(emitter->output, "    lis 9, 32752\n");                /* 0x7FF00000 */
        fprintf(emitter->output, "    or 7, 7, 9\n");
        fprintf(emitter->output, "    rlwinm 9, 11, 21, 12, 31\n");
        fprintf(emitter->output, "    or 7, 7, 9\n");
        fprintf(emitter->output, "    li 8, 0\n");
        fprintf(emitter->output, "    b L_f80_load\n");
        fprintf(emitter->output, "L_f80_norm:\n");
        fprintf(emitter->output, "    addi 8, 8, -15360\n");
        fprintf(emitter->output, "    cmpwi 0, 8, 0\n");
        fprintf(emitter->output, "    bgt L_f80_pos\n");
        fprintf(emitter->output, "    li 8, 0\n");
        fprintf(emitter->output, "    b L_f80_load\n");
        fprintf(emitter->output, "L_f80_pos:\n");
        fprintf(emitter->output, "    cmpwi 0, 8, 2047\n");
        fprintf(emitter->output, "    blt L_f80_pack\n");
        fprintf(emitter->output, "    lis 9, 32752\n");
        fprintf(emitter->output, "    or 7, 7, 9\n");
        fprintf(emitter->output, "    li 8, 0\n");
        fprintf(emitter->output, "    b L_f80_load\n");
        fprintf(emitter->output, "L_f80_pack:\n");
        fprintf(emitter->output, "    rlwinm 8, 8, 20, 1, 11\n");      /* exp11 << 20 */
        fprintf(emitter->output, "    rlwinm 9, 11, 21, 12, 31\n");    /* (m_hi >> 11) & 0xFFFFF */
        fprintf(emitter->output, "    or 7, 7, 8\n");
        fprintf(emitter->output, "    or 7, 7, 9\n");
        fprintf(emitter->output, "    rlwinm 8, 11, 21, 0, 10\n");     /* (m_hi & 0x7FF) << 21 */
        fprintf(emitter->output, "    rlwinm 10, 12, 21, 11, 31\n");   /* m_lo >> 11 */
        fprintf(emitter->output, "    or 8, 8, 10\n");
        fprintf(emitter->output, "L_f80_load:\n");
        fprintf(emitter->output, "    stw 7, 24(1)\n");
        fprintf(emitter->output, "    stw 8, 28(1)\n");
        fprintf(emitter->output, "    lfd 1, 24(1)\n");
        fprintf(emitter->output, "    addi 1, 1, 32\n");
        fprintf(emitter->output, "    blr\n\n");

        /* IEEE-754 binary64 (f1) -> 80-bit extended (r3, r4, r5) */
        fprintf(emitter->output, "    .csect .text[PR]\n");
        fprintf(emitter->output, "    .align 2\n");
        fprintf(emitter->output, ".__zig_f64_to_f80:\n");
        fprintf(emitter->output, "    stwu 1, -32(1)\n");
        fprintf(emitter->output, "    stfd 1, 24(1)\n");
        fprintf(emitter->output, "    lwz 7, 24(1)\n");
        fprintf(emitter->output, "    lwz 8, 28(1)\n");
        fprintf(emitter->output, "    addi 1, 1, 32\n");
        fprintf(emitter->output, "    rlwinm 9, 7, 0, 0, 0\n");        /* sign */
        fprintf(emitter->output, "    rlwinm 10, 7, 12, 21, 31\n");    /* exp11 */
        fprintf(emitter->output, "    cmpwi 0, 10, 0\n");
        fprintf(emitter->output, "    bne L_f64_to_f80_nz\n");
        fprintf(emitter->output, "    mr 3, 9\n");
        fprintf(emitter->output, "    li 4, 0\n");
        fprintf(emitter->output, "    li 5, 0\n");
        fprintf(emitter->output, "    blr\n");
        fprintf(emitter->output, "L_f64_to_f80_nz:\n");
        fprintf(emitter->output, "    cmpwi 0, 10, 2047\n");
        fprintf(emitter->output, "    bne L_f64_to_f80_norm\n");
        fprintf(emitter->output, "    li 10, 32767\n");
        fprintf(emitter->output, "    b L_f64_to_f80_pack\n");
        fprintf(emitter->output, "L_f64_to_f80_norm:\n");
        fprintf(emitter->output, "    addi 10, 10, 15360\n");
        fprintf(emitter->output, "L_f64_to_f80_pack:\n");
        fprintf(emitter->output, "    rlwinm 10, 10, 16, 1, 15\n");    /* exp15 << 16 */
        fprintf(emitter->output, "    lis 11, -32768\n");              /* explicit integer bit */
        fprintf(emitter->output, "    rlwinm 12, 7, 11, 1, 20\n");     /* (w0 & 0xFFFFF) << 11 */
        fprintf(emitter->output, "    or 11, 11, 12\n");
        fprintf(emitter->output, "    rlwinm 12, 8, 11, 21, 31\n");    /* w1 >> 21 */
        fprintf(emitter->output, "    or 11, 11, 12\n");               /* r11 = m_hi */
        fprintf(emitter->output, "    rlwinm 12, 8, 11, 0, 20\n");     /* r12 = m_lo */
        fprintf(emitter->output, "    rlwinm 3, 11, 16, 16, 31\n");    /* m_hi >> 16 */
        fprintf(emitter->output, "    or 3, 3, 9\n");
        fprintf(emitter->output, "    or 3, 3, 10\n");
        fprintf(emitter->output, "    rlwinm 4, 11, 16, 0, 15\n");     /* m_hi << 16 */
        fprintf(emitter->output, "    rlwinm 5, 12, 16, 16, 31\n");    /* m_lo >> 16 */
        fprintf(emitter->output, "    or 4, 4, 5\n");
        fprintf(emitter->output, "    andi. 5, 12, 65535\n");          /* m_lo & 0xFFFF */
        fprintf(emitter->output, "    blr\n\n");
    }

    if (emitter->uses_f128_helpers) {
        /* IEEE-754 binary128 (r3, r4, r5, r6) -> binary64 (f1) */
        fprintf(emitter->output, "    .csect .text[PR]\n");
        fprintf(emitter->output, "    .align 2\n");
        fprintf(emitter->output, ".__zig_f128_to_f64:\n");
        fprintf(emitter->output, "    stwu 1, -32(1)\n");
        fprintf(emitter->output, "    rlwinm 7, 3, 0, 0, 0\n");        /* sign */
        fprintf(emitter->output, "    rlwinm 8, 3, 16, 17, 31\n");     /* exp15 */
        fprintf(emitter->output, "    cmpwi 0, 8, 0\n");
        fprintf(emitter->output, "    bne L_f128_not_zero\n");
        fprintf(emitter->output, "    li 8, 0\n");
        fprintf(emitter->output, "    b L_f128_load\n");
        fprintf(emitter->output, "L_f128_not_zero:\n");
        fprintf(emitter->output, "    cmpwi 0, 8, 32767\n");
        fprintf(emitter->output, "    bne L_f128_norm\n");
        fprintf(emitter->output, "    lis 9, 32752\n");                /* 0x7FF00000 */
        fprintf(emitter->output, "    or 7, 7, 9\n");
        fprintf(emitter->output, "    rlwinm 9, 3, 4, 12, 27\n");
        fprintf(emitter->output, "    or 7, 7, 9\n");
        fprintf(emitter->output, "    rlwinm 8, 4, 4, 0, 27\n");
        fprintf(emitter->output, "    b L_f128_load\n");
        fprintf(emitter->output, "L_f128_norm:\n");
        fprintf(emitter->output, "    addi 8, 8, -15360\n");
        fprintf(emitter->output, "    cmpwi 0, 8, 0\n");
        fprintf(emitter->output, "    bgt L_f128_pos\n");
        fprintf(emitter->output, "    li 8, 0\n");
        fprintf(emitter->output, "    b L_f128_load\n");
        fprintf(emitter->output, "L_f128_pos:\n");
        fprintf(emitter->output, "    cmpwi 0, 8, 2047\n");
        fprintf(emitter->output, "    blt L_f128_pack\n");
        fprintf(emitter->output, "    lis 9, 32752\n");
        fprintf(emitter->output, "    or 7, 7, 9\n");
        fprintf(emitter->output, "    li 8, 0\n");
        fprintf(emitter->output, "    b L_f128_load\n");
        fprintf(emitter->output, "L_f128_pack:\n");
        fprintf(emitter->output, "    rlwinm 8, 8, 20, 1, 11\n");      /* exp11 << 20 */
        fprintf(emitter->output, "    rlwinm 9, 3, 4, 12, 27\n");      /* (q0 & 0xFFFF) << 4 */
        fprintf(emitter->output, "    rlwinm 10, 4, 4, 28, 31\n");     /* q1 >> 28 */
        fprintf(emitter->output, "    or 7, 7, 8\n");
        fprintf(emitter->output, "    or 7, 7, 9\n");
        fprintf(emitter->output, "    or 7, 7, 10\n");
        fprintf(emitter->output, "    rlwinm 8, 4, 4, 0, 27\n");       /* q1 << 4 */
        fprintf(emitter->output, "    rlwinm 9, 5, 4, 28, 31\n");      /* q2 >> 28 */
        fprintf(emitter->output, "    or 8, 8, 9\n");
        fprintf(emitter->output, "L_f128_load:\n");
        fprintf(emitter->output, "    stw 7, 24(1)\n");
        fprintf(emitter->output, "    stw 8, 28(1)\n");
        fprintf(emitter->output, "    lfd 1, 24(1)\n");
        fprintf(emitter->output, "    addi 1, 1, 32\n");
        fprintf(emitter->output, "    blr\n\n");

        /* IEEE-754 binary64 (f1) -> binary128 (r3, r4, r5, r6) */
        fprintf(emitter->output, "    .csect .text[PR]\n");
        fprintf(emitter->output, "    .align 2\n");
        fprintf(emitter->output, ".__zig_f64_to_f128:\n");
        fprintf(emitter->output, "    stwu 1, -32(1)\n");
        fprintf(emitter->output, "    stfd 1, 24(1)\n");
        fprintf(emitter->output, "    lwz 7, 24(1)\n");
        fprintf(emitter->output, "    lwz 8, 28(1)\n");
        fprintf(emitter->output, "    addi 1, 1, 32\n");
        fprintf(emitter->output, "    rlwinm 9, 7, 0, 0, 0\n");        /* sign */
        fprintf(emitter->output, "    rlwinm 10, 7, 12, 21, 31\n");    /* exp11 */
        fprintf(emitter->output, "    cmpwi 0, 10, 0\n");
        fprintf(emitter->output, "    bne L_f64_to_f128_nz\n");
        fprintf(emitter->output, "    mr 3, 9\n");
        fprintf(emitter->output, "    li 4, 0\n");
        fprintf(emitter->output, "    li 5, 0\n");
        fprintf(emitter->output, "    li 6, 0\n");
        fprintf(emitter->output, "    blr\n");
        fprintf(emitter->output, "L_f64_to_f128_nz:\n");
        fprintf(emitter->output, "    cmpwi 0, 10, 2047\n");
        fprintf(emitter->output, "    bne L_f64_to_f128_norm\n");
        fprintf(emitter->output, "    li 10, 32767\n");
        fprintf(emitter->output, "    b L_f64_to_f128_pack\n");
        fprintf(emitter->output, "L_f64_to_f128_norm:\n");
        fprintf(emitter->output, "    addi 10, 10, 15360\n");
        fprintf(emitter->output, "L_f64_to_f128_pack:\n");
        fprintf(emitter->output, "    rlwinm 10, 10, 16, 1, 15\n");    /* exp15 << 16 */
        fprintf(emitter->output, "    rlwinm 3, 7, 28, 16, 31\n");     /* (w0 & 0xFFFF0) >> 4 */
        fprintf(emitter->output, "    or 3, 3, 9\n");
        fprintf(emitter->output, "    or 3, 3, 10\n");
        fprintf(emitter->output, "    rlwinm 4, 7, 28, 0, 3\n");       /* (w0 & 0xF) << 28 */
        fprintf(emitter->output, "    rlwinm 11, 8, 28, 4, 31\n");     /* w1 >> 4 */
        fprintf(emitter->output, "    or 4, 4, 11\n");
        fprintf(emitter->output, "    rlwinm 5, 8, 28, 0, 3\n");       /* (w1 & 0xF) << 28 */
        fprintf(emitter->output, "    li 6, 0\n");
        fprintf(emitter->output, "    blr\n\n");
    }

    /* Emit global variables in .data[RW] */
    fprintf(emitter->output, "    .csect .data[RW]\n");
    fprintf(emitter->output, "    .align 2\n");
    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_VARIABLE && decl->resolved_symbol != NULL &&
            decl->resolved_symbol->kind == SYMBOL_GLOBAL_VARIABLE &&
            !decl->resolved_symbol->has_const_int_value) {
            uint32_t_c89 sz = decl->resolved_symbol->type->size_bytes;
            int32_t_c89 init_val = 0;
            StringSlice ename = decl->emitted_name;

            if (decl->data.variable.initializer != NULL &&
                decl->data.variable.initializer->kind == EXPR_INTEGER_LITERAL) {
                init_val = (int32_t_c89)decl->data.variable.initializer->data.integer_literal.value_lo;
            }
            if (decl->resolved_symbol->type->kind == SEM_TYPE_FLOAT &&
                decl->data.variable.initializer != NULL &&
                decl->data.variable.initializer->kind == EXPR_FLOAT_LITERAL) {
                uint32_t_c89 endian_probe = 1U;
                bool_c89 host_le = (*((unsigned char *)&endian_probe) == 1U) ? BOOL_TRUE : BOOL_FALSE;
                if (sz == 4U) {
                    float fval = (float)decl->data.variable.initializer->data.float_literal.value;
                    uint32_t_c89 bits = 0U;
                    memcpy(&bits, &fval, 4U);
                    fprintf(emitter->output, "    .align 2\n");
                    if (decl->linkage == LINKAGE_EXPORT) {
                        fprintf(emitter->output, "    .globl %.*s\n", (int)ename.length, ename.data);
                        fprintf(emitter->output, "%.*s:\n", (int)ename.length, ename.data);
                    } else {
                        fprintf(emitter->output, "g_%.*s:\n", (int)ename.length, ename.data);
                    }
                    fprintf(emitter->output, "    .long 0x%08lx\n", (unsigned long)bits);
                } else if (sz == 16U) {
                    double dval = decl->data.variable.initializer->data.float_literal.value;
                    uint32_t_c89 words[2];
                    uint32_t_c89 hi_w;
                    uint32_t_c89 lo_w;
                    uint32_t_c89 sign_w;
                    uint32_t_c89 exp11;
                    uint32_t_c89 exp15;
                    uint32_t_c89 q0 = 0U, q1 = 0U, q2 = 0U, q3 = 0U;
                    memcpy(words, &dval, 8U);
                    if (host_le) {
                        hi_w = words[1];
                        lo_w = words[0];
                    } else {
                        hi_w = words[0];
                        lo_w = words[1];
                    }
                    sign_w = hi_w & 0x80000000UL;
                    exp11 = (hi_w >> 20) & 0x7FFU;
                    if (exp11 == 0U) {
                        q0 = sign_w;
                    } else {
                        exp15 = (exp11 == 2047U) ? 32767U : (exp11 + 15360U);
                        if (decl->resolved_symbol->type->data.float_type.bit_width == 80U) {
                            uint32_t_c89 m_hi = 0x80000000UL | ((hi_w & 0xFFFFFUL) << 11) | (lo_w >> 21);
                            uint32_t_c89 m_lo = lo_w << 11;
                            q0 = sign_w | (exp15 << 16) | (m_hi >> 16);
                            q1 = (m_hi << 16) | (m_lo >> 16);
                            q2 = (m_lo & 0xFFFFUL) << 16;
                            q3 = 0U;
                        } else {
                            q0 = sign_w | (exp15 << 16) | ((hi_w & 0xFFFFFUL) >> 4);
                            q1 = ((hi_w & 0xFUL) << 28) | (lo_w >> 4);
                            q2 = (lo_w & 0xFUL) << 28;
                            q3 = 0U;
                        }
                    }
                    fprintf(emitter->output, "    .align 3\n");
                    if (decl->linkage == LINKAGE_EXPORT) {
                        fprintf(emitter->output, "    .globl %.*s\n", (int)ename.length, ename.data);
                        fprintf(emitter->output, "%.*s:\n", (int)ename.length, ename.data);
                    } else {
                        fprintf(emitter->output, "g_%.*s:\n", (int)ename.length, ename.data);
                    }
                    fprintf(emitter->output, "    .long 0x%08lx, 0x%08lx, 0x%08lx, 0x%08lx\n",
                            (unsigned long)q0, (unsigned long)q1, (unsigned long)q2, (unsigned long)q3);
                } else {
                    double dval = decl->data.variable.initializer->data.float_literal.value;
                    uint32_t_c89 words[2];
                    uint32_t_c89 hi_w;
                    uint32_t_c89 lo_w;
                    memcpy(words, &dval, 8U);
                    if (host_le) {
                        hi_w = words[1];
                        lo_w = words[0];
                    } else {
                        hi_w = words[0];
                        lo_w = words[1];
                    }
                    fprintf(emitter->output, "    .align 3\n");
                    if (decl->linkage == LINKAGE_EXPORT) {
                        fprintf(emitter->output, "    .globl %.*s\n", (int)ename.length, ename.data);
                        fprintf(emitter->output, "%.*s:\n", (int)ename.length, ename.data);
                    } else {
                        fprintf(emitter->output, "g_%.*s:\n", (int)ename.length, ename.data);
                    }
                    fprintf(emitter->output, "    .long 0x%08lx, 0x%08lx\n",
                            (unsigned long)hi_w, (unsigned long)lo_w);
                }
                continue;
            }
            if (decl->resolved_symbol->type->kind == SEM_TYPE_SLICE &&
                decl->data.variable.initializer != NULL &&
                decl->data.variable.initializer->kind == EXPR_STRING_LITERAL) {
                uint32_t_c89 sid = intern_string_literal(emitter,
                                                         decl->data.variable.initializer->data.string_literal.bytes,
                                                         decl->data.variable.initializer->data.string_literal.length);
                fprintf(emitter->output, "    .align 2\n");
                if (decl->linkage == LINKAGE_EXPORT) {
                    fprintf(emitter->output, "    .globl %.*s\n", (int)ename.length, ename.data);
                    fprintf(emitter->output, "%.*s:\n", (int)ename.length, ename.data);
                } else {
                    fprintf(emitter->output, "g_%.*s:\n", (int)ename.length, ename.data);
                }
                fprintf(emitter->output, "    .long L_str_%lu, %lu\n",
                        (unsigned long)sid,
                        (unsigned long)decl->data.variable.initializer->data.string_literal.length);
                continue;
            }
            if (decl->resolved_symbol->type->kind == SEM_TYPE_POINTER &&
                decl->data.variable.initializer != NULL &&
                decl->data.variable.initializer->kind == EXPR_STRING_LITERAL) {
                uint32_t_c89 sid = intern_string_literal(emitter,
                                                         decl->data.variable.initializer->data.string_literal.bytes,
                                                         decl->data.variable.initializer->data.string_literal.length);
                fprintf(emitter->output, "    .align 2\n");
                if (decl->linkage == LINKAGE_EXPORT) {
                    fprintf(emitter->output, "    .globl %.*s\n", (int)ename.length, ename.data);
                    fprintf(emitter->output, "%.*s:\n", (int)ename.length, ename.data);
                } else {
                    fprintf(emitter->output, "g_%.*s:\n", (int)ename.length, ename.data);
                }
                fprintf(emitter->output, "    .long L_str_%lu\n", (unsigned long)sid);
                continue;
            }
            if (decl->linkage == LINKAGE_EXPORT) {
                fprintf(emitter->output, "    .globl %.*s\n", (int)ename.length, ename.data);
                fprintf(emitter->output, "%.*s:\n", (int)ename.length, ename.data);
            } else {
                fprintf(emitter->output, "g_%.*s:\n", (int)ename.length, ename.data);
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

    /* Emit read-only string and float constant pool */
    if (emitter->first_string != NULL || emitter->first_float != NULL || emitter->uses_i2f_bias) {
        fprintf(emitter->output, "    .csect .rodata[RO]\n");
        fprintf(emitter->output, "    .align 3\n");
        if (emitter->uses_i2f_bias) {
            fprintf(emitter->output, "L_i2f_bias:\n");
            fprintf(emitter->output, "    .long 0x43300000, 0x80000000\n");
        }
        for (flt_entry = emitter->first_float; flt_entry != NULL; flt_entry = flt_entry->next) {
            uint32_t_c89 endian_probe = 1U;
            bool_c89 host_little_endian = (*(unsigned char *)&endian_probe == 1U) ? BOOL_TRUE : BOOL_FALSE;

            if (flt_entry->is_f32) {
                float fval = (float)flt_entry->value;
                uint32_t_c89 bits = 0U;
                memcpy(&bits, &fval, 4U);
                fprintf(emitter->output, "    .align 2\n");
                fprintf(emitter->output, "L_flt_%lu:\n", (unsigned long)flt_entry->id);
                fprintf(emitter->output, "    .long 0x%08lx\n", (unsigned long)bits);
            } else {
                double dval = flt_entry->value;
                uint32_t_c89 words[2];
                uint32_t_c89 hi_word;
                uint32_t_c89 lo_word;
                memcpy(words, &dval, 8U);
                if (host_little_endian) {
                    hi_word = words[1];
                    lo_word = words[0];
                } else {
                    hi_word = words[0];
                    lo_word = words[1];
                }
                fprintf(emitter->output, "    .align 3\n");
                fprintf(emitter->output, "L_flt_%lu:\n", (unsigned long)flt_entry->id);
                fprintf(emitter->output, "    .long 0x%08lx, 0x%08lx\n",
                        (unsigned long)hi_word, (unsigned long)lo_word);
            }
        }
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

    /* Emit TOC entries */
    fprintf(emitter->output, "    .toc\n");
    if (emitter->uses_i2f_bias) {
        fprintf(emitter->output, "T_i2f_bias:\n");
        fprintf(emitter->output, "    .tc L_i2f_bias[TC], L_i2f_bias\n");
    }
    for (flt_entry = emitter->first_float; flt_entry != NULL; flt_entry = flt_entry->next) {
        fprintf(emitter->output, "T_flt_%lu:\n", (unsigned long)flt_entry->id);
        fprintf(emitter->output, "    .tc L_flt_%lu[TC], L_flt_%lu\n",
                (unsigned long)flt_entry->id, (unsigned long)flt_entry->id);
    }
    for (str_entry = emitter->first_string; str_entry != NULL; str_entry = str_entry->next) {
        fprintf(emitter->output, "T_str_%lu:\n", (unsigned long)str_entry->id);
        fprintf(emitter->output, "    .tc L_str_%lu[TC], L_str_%lu\n",
                (unsigned long)str_entry->id, (unsigned long)str_entry->id);
    }
    for (decl = unit->first_decl; decl != NULL; decl = decl->next) {
        if (decl->kind == DECL_VARIABLE && decl->resolved_symbol != NULL &&
            decl->resolved_symbol->kind == SYMBOL_GLOBAL_VARIABLE &&
            !decl->resolved_symbol->has_const_int_value) {
            StringSlice ename = decl->emitted_name;
            fprintf(emitter->output, "T_g_%.*s:\n", (int)ename.length, ename.data);
            if (decl->linkage == LINKAGE_EXPORT) {
                fprintf(emitter->output, "    .tc %.*s[TC], %.*s\n",
                        (int)ename.length, ename.data, (int)ename.length, ename.data);
            } else {
                fprintf(emitter->output, "    .tc g_%.*s[TC], g_%.*s\n",
                        (int)ename.length, ename.data, (int)ename.length, ename.data);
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
