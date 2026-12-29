#include "ast_clone.h"

#include <string.h>

static ExpressionListItem *clone_expr_list(MemoryArena *arena, const ExpressionListItem *src) {
    ExpressionListItem *head = NULL;
    ExpressionListItem *tail = NULL;
    const ExpressionListItem *curr;

    for (curr = src; curr != NULL; curr = curr->next) {
        ExpressionListItem *item;
        item = (ExpressionListItem *)memory_arena_allocate_zeroed(arena, sizeof(ExpressionListItem));
        item->expression = ast_clone_expression(arena, curr->expression);
        if (tail == NULL) {
            head = item;
        } else {
            tail->next = item;
        }
        tail = item;
    }
    return head;
}

static StructFieldDecl *clone_struct_fields(MemoryArena *arena, const StructFieldDecl *src) {
    StructFieldDecl *head = NULL;
    StructFieldDecl *tail = NULL;
    const StructFieldDecl *curr;

    for (curr = src; curr != NULL; curr = curr->next) {
        StructFieldDecl *f;
        f = (StructFieldDecl *)memory_arena_allocate_zeroed(arena, sizeof(StructFieldDecl));
        f->name = curr->name;
        f->location = curr->location;
        f->type_expr = ast_clone_type_expr(arena, curr->type_expr);
        f->align_expr = ast_clone_expression(arena, curr->align_expr);
        if (tail == NULL) {
            head = f;
        } else {
            tail->next = f;
        }
        tail = f;
    }
    return head;
}

static EnumVariantDecl *clone_enum_variants(MemoryArena *arena, const EnumVariantDecl *src) {
    EnumVariantDecl *head = NULL;
    EnumVariantDecl *tail = NULL;
    const EnumVariantDecl *curr;

    for (curr = src; curr != NULL; curr = curr->next) {
        EnumVariantDecl *v;
        v = (EnumVariantDecl *)memory_arena_allocate_zeroed(arena, sizeof(EnumVariantDecl));
        v->name = curr->name;
        v->location = curr->location;
        v->value_expr = ast_clone_expression(arena, curr->value_expr);
        if (tail == NULL) {
            head = v;
        } else {
            tail->next = v;
        }
        tail = v;
    }
    return head;
}

TypeExpression *ast_clone_type_expr(MemoryArena *arena, const TypeExpression *src) {
    TypeExpression *dst;

    if (src == NULL) {
        return NULL;
    }
    dst = (TypeExpression *)memory_arena_allocate_zeroed(arena, sizeof(TypeExpression));
    memcpy(dst, src, sizeof(TypeExpression));
    dst->resolved_type = NULL;

    switch (src->kind) {
        case TYPE_EXPR_NAMED:
        case TYPE_EXPR_THIS:
        case TYPE_EXPR_ANYTYPE:
            break;
        case TYPE_EXPR_QUALIFIED:
            dst->data.qualified.base_module = ast_clone_type_expr(arena, src->data.qualified.base_module);
            break;
        case TYPE_EXPR_TYPEOF:
        case TYPE_EXPR_SYNTH_TYPE:
            dst->data.typeof_type.target_expr = ast_clone_expression(arena, src->data.typeof_type.target_expr);
            break;
        case TYPE_EXPR_CALL:
            dst->data.type_call.callee_module = ast_clone_type_expr(arena, src->data.type_call.callee_module);
            dst->data.type_call.first_arg = clone_expr_list(arena, src->data.type_call.first_arg);
            break;
        case TYPE_EXPR_POINTER:
            dst->data.pointer.align_expr = ast_clone_expression(arena, src->data.pointer.align_expr);
            dst->data.pointer.element_type = ast_clone_type_expr(arena, src->data.pointer.element_type);
            break;
        case TYPE_EXPR_SLICE:
            dst->data.slice.element_type = ast_clone_type_expr(arena, src->data.slice.element_type);
            break;
        case TYPE_EXPR_ARRAY:
        case TYPE_EXPR_VECTOR:
            dst->data.array.length_expr = ast_clone_expression(arena, src->data.array.length_expr);
            dst->data.array.element_type = ast_clone_type_expr(arena, src->data.array.element_type);
            break;
        case TYPE_EXPR_STRUCT: {
            Declaration *dtail = NULL;
            const Declaration *m;
            dst->data.struct_type.first_field = clone_struct_fields(arena, src->data.struct_type.first_field);
            dst->data.struct_type.first_decl = NULL;
            for (m = src->data.struct_type.first_decl; m != NULL; m = m->next) {
                Declaration *cm = ast_clone_declaration(arena, m);
                if (dtail == NULL) {
                    dst->data.struct_type.first_decl = cm;
                } else {
                    dtail->next = cm;
                }
                dtail = cm;
            }
            break;
        }
        case TYPE_EXPR_UNION:
            dst->data.union_type.tag_enum_type = ast_clone_type_expr(arena, src->data.union_type.tag_enum_type);
            dst->data.union_type.first_field = clone_struct_fields(arena, src->data.union_type.first_field);
            break;
        case TYPE_EXPR_ENUM:
            dst->data.enum_type.backing_type = ast_clone_type_expr(arena, src->data.enum_type.backing_type);
            dst->data.enum_type.first_variant = clone_enum_variants(arena, src->data.enum_type.first_variant);
            break;
        case TYPE_EXPR_OPAQUE: {
            Declaration *dtail = NULL;
            const Declaration *m;
            dst->data.opaque_type.first_decl = NULL;
            for (m = src->data.opaque_type.first_decl; m != NULL; m = m->next) {
                Declaration *cm = ast_clone_declaration(arena, m);
                if (dtail == NULL) dst->data.opaque_type.first_decl = cm;
                else dtail->next = cm;
                dtail = cm;
            }
            break;
        }
        case TYPE_EXPR_OPTIONAL:
            dst->data.optional_type.child_type = ast_clone_type_expr(arena, src->data.optional_type.child_type);
            break;
        case TYPE_EXPR_ERROR_SET:
            dst->data.error_set.first_error = clone_enum_variants(arena, src->data.error_set.first_error);
            break;
        case TYPE_EXPR_ERROR_UNION:
            dst->data.error_union.error_set_type = ast_clone_type_expr(arena, src->data.error_union.error_set_type);
            dst->data.error_union.payload_type = ast_clone_type_expr(arena, src->data.error_union.payload_type);
            break;
        case TYPE_EXPR_FUNCTION: {
            TypeListItem *ptail = NULL;
            const TypeListItem *p;
            dst->data.function_type.first_param_type = NULL;
            for (p = src->data.function_type.first_param_type; p != NULL; p = p->next) {
                TypeListItem *cp = (TypeListItem *)memory_arena_allocate_zeroed(arena, sizeof(TypeListItem));
                cp->type_expr = ast_clone_type_expr(arena, p->type_expr);
                if (ptail == NULL) {
                    dst->data.function_type.first_param_type = cp;
                } else {
                    ptail->next = cp;
                }
                ptail = cp;
            }
            dst->data.function_type.return_type = ast_clone_type_expr(arena, src->data.function_type.return_type);
            break;
        }
    }
    return dst;
}

Expression *ast_clone_expression(MemoryArena *arena, const Expression *src) {
    Expression *dst;

    if (src == NULL) {
        return NULL;
    }
    dst = (Expression *)memory_arena_allocate_zeroed(arena, sizeof(Expression));
    memcpy(dst, src, sizeof(Expression));
    dst->resolved_type = NULL;

    switch (src->kind) {
        case EXPR_INTEGER_LITERAL:
        case EXPR_FLOAT_LITERAL:
        case EXPR_CHARACTER_LITERAL:
        case EXPR_STRING_LITERAL:
        case EXPR_BOOLEAN_LITERAL:
        case EXPR_UNDEFINED_LITERAL:
        case EXPR_NULL_LITERAL:
        case EXPR_UNREACHABLE:
        case EXPR_ENUM_LITERAL:
        case EXPR_ERROR_VALUE:
            break;
        case EXPR_IDENTIFIER:
            dst->data.identifier.resolved_symbol = NULL;
            break;
        case EXPR_TYPE_LITERAL:
            dst->data.type_literal.type_expr = ast_clone_type_expr(arena, src->data.type_literal.type_expr);
            break;
        case EXPR_UNARY:
            dst->data.unary.operand = ast_clone_expression(arena, src->data.unary.operand);
            break;
        case EXPR_BINARY:
            dst->data.binary.left = ast_clone_expression(arena, src->data.binary.left);
            dst->data.binary.right = ast_clone_expression(arena, src->data.binary.right);
            break;
        case EXPR_CALL:
            dst->data.call.callee = ast_clone_expression(arena, src->data.call.callee);
            dst->data.call.first_arg = clone_expr_list(arena, src->data.call.first_arg);
            dst->data.call.is_method_call = BOOL_FALSE;
            dst->data.call.receiver_needs_address = BOOL_FALSE;
            dst->data.call.method_receiver = NULL;
            dst->data.call.resolved_method = NULL;
            dst->data.call.comptime_arg_mask = 0U;
            break;
        case EXPR_BUILTIN_CALL:
            dst->data.builtin_call.type_arg = ast_clone_type_expr(arena, src->data.builtin_call.type_arg);
            dst->data.builtin_call.first_arg = clone_expr_list(arena, src->data.builtin_call.first_arg);
            break;
        case EXPR_INDEX:
            dst->data.index_access.base = ast_clone_expression(arena, src->data.index_access.base);
            dst->data.index_access.index = ast_clone_expression(arena, src->data.index_access.index);
            break;
        case EXPR_SLICE:
            dst->data.slice_expr.base = ast_clone_expression(arena, src->data.slice_expr.base);
            dst->data.slice_expr.start_expr = ast_clone_expression(arena, src->data.slice_expr.start_expr);
            dst->data.slice_expr.end_expr = ast_clone_expression(arena, src->data.slice_expr.end_expr);
            break;
        case EXPR_FIELD_ACCESS:
            dst->data.field_access.base = ast_clone_expression(arena, src->data.field_access.base);
            dst->data.field_access.resolved_offset = 0;
            dst->data.field_access.resolved_method = NULL;
            dst->data.field_access.resolved_module_symbol = NULL;
            break;
        case EXPR_DEREFERENCE:
            dst->data.dereference.operand = ast_clone_expression(arena, src->data.dereference.operand);
            break;
        case EXPR_UNWRAP_OPTIONAL:
            dst->data.unwrap_optional.operand = ast_clone_expression(arena, src->data.unwrap_optional.operand);
            break;
        case EXPR_ORELSE:
            dst->data.orelse_expr.left = ast_clone_expression(arena, src->data.orelse_expr.left);
            dst->data.orelse_expr.right = ast_clone_expression(arena, src->data.orelse_expr.right);
            dst->data.orelse_expr.fallback_stmt = ast_clone_statement(arena, src->data.orelse_expr.fallback_stmt);
            break;
        case EXPR_TRY:
            dst->data.try_expr.operand = ast_clone_expression(arena, src->data.try_expr.operand);
            break;
        case EXPR_CATCH:
            dst->data.catch_expr.left = ast_clone_expression(arena, src->data.catch_expr.left);
            dst->data.catch_expr.capture_symbol = NULL;
            dst->data.catch_expr.fallback_expr = ast_clone_expression(arena, src->data.catch_expr.fallback_expr);
            dst->data.catch_expr.fallback_stmt = ast_clone_statement(arena, src->data.catch_expr.fallback_stmt);
            break;
        case EXPR_IF:
            dst->data.if_expr.condition = ast_clone_expression(arena, src->data.if_expr.condition);
            dst->data.if_expr.then_expr = ast_clone_expression(arena, src->data.if_expr.then_expr);
            dst->data.if_expr.else_expr = ast_clone_expression(arena, src->data.if_expr.else_expr);
            break;
        case EXPR_SWITCH: {
            SwitchProng *ptail = NULL;
            const SwitchProng *p;
            dst->data.switch_expr.subject = ast_clone_expression(arena, src->data.switch_expr.subject);
            dst->data.switch_expr.first_prong = NULL;
            for (p = src->data.switch_expr.first_prong; p != NULL; p = p->next) {
                SwitchProng *cp = (SwitchProng *)memory_arena_allocate_zeroed(arena, sizeof(SwitchProng));
                SwitchCaseItem *ctail = NULL;
                const SwitchCaseItem *ci;
                memcpy(cp, p, sizeof(SwitchProng));
                cp->next = NULL;
                cp->capture_symbol = NULL;
                cp->first_case = NULL;
                for (ci = p->first_case; ci != NULL; ci = ci->next) {
                    SwitchCaseItem *cci = (SwitchCaseItem *)memory_arena_allocate_zeroed(arena, sizeof(SwitchCaseItem));
                    cci->low_expr = ast_clone_expression(arena, ci->low_expr);
                    cci->high_expr = ast_clone_expression(arena, ci->high_expr);
                    if (ctail == NULL) {
                        cp->first_case = cci;
                    } else {
                        ctail->next = cci;
                    }
                    ctail = cci;
                }
                cp->result_expr = ast_clone_expression(arena, p->result_expr);
                cp->result_stmt = ast_clone_statement(arena, p->result_stmt);
                if (ptail == NULL) {
                    dst->data.switch_expr.first_prong = cp;
                } else {
                    ptail->next = cp;
                }
                ptail = cp;
            }
            break;
        }
        case EXPR_LABELED_BLOCK:
            dst->data.labeled_block.body = ast_clone_statement(arena, src->data.labeled_block.body);
            break;
        case EXPR_INLINE_ASM: {
            AsmOperand *otail = NULL;
            AsmOperand *itail = NULL;
            const AsmOperand *op;
            dst->data.inline_asm.first_output = NULL;
            dst->data.inline_asm.first_input = NULL;
            for (op = src->data.inline_asm.first_output; op != NULL; op = op->next) {
                AsmOperand *cop = (AsmOperand *)memory_arena_allocate_zeroed(arena, sizeof(AsmOperand));
                memcpy(cop, op, sizeof(AsmOperand));
                cop->next = NULL;
                cop->return_type_expr = ast_clone_type_expr(arena, op->return_type_expr);
                cop->operand_expr = ast_clone_expression(arena, op->operand_expr);
                if (otail == NULL) dst->data.inline_asm.first_output = cop;
                else otail->next = cop;
                otail = cop;
            }
            for (op = src->data.inline_asm.first_input; op != NULL; op = op->next) {
                AsmOperand *cop = (AsmOperand *)memory_arena_allocate_zeroed(arena, sizeof(AsmOperand));
                memcpy(cop, op, sizeof(AsmOperand));
                cop->next = NULL;
                cop->operand_expr = ast_clone_expression(arena, op->operand_expr);
                if (itail == NULL) dst->data.inline_asm.first_input = cop;
                else itail->next = cop;
                itail = cop;
            }
            break;
        }
        case EXPR_COMPTIME:
            dst->data.unary.operand = ast_clone_expression(arena, src->data.unary.operand);
            break;
        case EXPR_STRUCT_INITIALIZER: {
            FieldInitializer *ftail = NULL;
            const FieldInitializer *fi;
            dst->data.struct_init.type_expr = ast_clone_type_expr(arena, src->data.struct_init.type_expr);
            dst->data.struct_init.first_field = NULL;
            for (fi = src->data.struct_init.first_field; fi != NULL; fi = fi->next) {
                FieldInitializer *cfi = (FieldInitializer *)memory_arena_allocate_zeroed(arena, sizeof(FieldInitializer));
                cfi->field_name = fi->field_name;
                cfi->location = fi->location;
                cfi->value = ast_clone_expression(arena, fi->value);
                if (ftail == NULL) {
                    dst->data.struct_init.first_field = cfi;
                } else {
                    ftail->next = cfi;
                }
                ftail = cfi;
            }
            break;
        }
        case EXPR_ARRAY_INITIALIZER:
            dst->data.array_init.type_expr = ast_clone_type_expr(arena, src->data.array_init.type_expr);
            dst->data.array_init.first_elem = clone_expr_list(arena, src->data.array_init.first_elem);
            break;
    }
    return dst;
}

Statement *ast_clone_statement(MemoryArena *arena, const Statement *src) {
    Statement *dst;

    if (src == NULL) {
        return NULL;
    }
    dst = (Statement *)memory_arena_allocate_zeroed(arena, sizeof(Statement));
    memcpy(dst, src, sizeof(Statement));
    dst->next = NULL;

    switch (src->kind) {
        case STMT_BLOCK: {
            Statement *tail = NULL;
            const Statement *s;
            dst->data.block.first_stmt = NULL;
            for (s = src->data.block.first_stmt; s != NULL; s = s->next) {
                Statement *cs = ast_clone_statement(arena, s);
                if (tail == NULL) {
                    dst->data.block.first_stmt = cs;
                } else {
                    tail->next = cs;
                }
                tail = cs;
            }
            break;
        }
        case STMT_VARIABLE_DECL:
            dst->data.var_decl.type_expr = ast_clone_type_expr(arena, src->data.var_decl.type_expr);
            dst->data.var_decl.align_expr = ast_clone_expression(arena, src->data.var_decl.align_expr);
            dst->data.var_decl.initializer = ast_clone_expression(arena, src->data.var_decl.initializer);
            dst->data.var_decl.resolved_symbol = NULL;
            break;
        case STMT_ASSIGNMENT:
            dst->data.assignment.target = ast_clone_expression(arena, src->data.assignment.target);
            dst->data.assignment.value = ast_clone_expression(arena, src->data.assignment.value);
            break;
        case STMT_EXPRESSION:
            dst->data.expr_stmt.expression = ast_clone_expression(arena, src->data.expr_stmt.expression);
            break;
        case STMT_IF:
            dst->data.if_stmt.condition = ast_clone_expression(arena, src->data.if_stmt.condition);
            dst->data.if_stmt.capture_symbol = NULL;
            dst->data.if_stmt.then_branch = ast_clone_statement(arena, src->data.if_stmt.then_branch);
            dst->data.if_stmt.else_branch = ast_clone_statement(arena, src->data.if_stmt.else_branch);
            break;
        case STMT_WHILE:
            dst->data.while_stmt.condition = ast_clone_expression(arena, src->data.while_stmt.condition);
            dst->data.while_stmt.capture_symbol = NULL;
            dst->data.while_stmt.continue_stmt = ast_clone_statement(arena, src->data.while_stmt.continue_stmt);
            dst->data.while_stmt.body = ast_clone_statement(arena, src->data.while_stmt.body);
            break;
        case STMT_FOR:
            dst->data.for_stmt.iterable = ast_clone_expression(arena, src->data.for_stmt.iterable);
            dst->data.for_stmt.range_end = ast_clone_expression(arena, src->data.for_stmt.range_end);
            dst->data.for_stmt.index_start = ast_clone_expression(arena, src->data.for_stmt.index_start);
            dst->data.for_stmt.elem_symbol = NULL;
            dst->data.for_stmt.index_symbol = NULL;
            dst->data.for_stmt.body = ast_clone_statement(arena, src->data.for_stmt.body);
            break;
        case STMT_RETURN:
            dst->data.return_stmt.value = ast_clone_expression(arena, src->data.return_stmt.value);
            break;
        case STMT_BREAK:
            dst->data.break_stmt.value = ast_clone_expression(arena, src->data.break_stmt.value);
            break;
        case STMT_CONTINUE:
            break;
        case STMT_DEFER:
        case STMT_ERRDEFER:
        case STMT_COMPTIME:
            dst->data.defer_stmt.deferred_stmt = ast_clone_statement(arena, src->data.defer_stmt.deferred_stmt);
            break;
    }
    return dst;
}

Declaration *ast_clone_declaration(MemoryArena *arena, const Declaration *src) {
    Declaration *dst;

    if (src == NULL) {
        return NULL;
    }
    dst = (Declaration *)memory_arena_allocate_zeroed(arena, sizeof(Declaration));
    memcpy(dst, src, sizeof(Declaration));
    dst->next = NULL;
    dst->resolved_symbol = NULL;

    if (src->kind == DECL_FUNCTION) {
        ParameterDecl *ptail = NULL;
        const ParameterDecl *p;
        dst->data.function.first_param = NULL;
        for (p = src->data.function.first_param; p != NULL; p = p->next) {
            ParameterDecl *cp = (ParameterDecl *)memory_arena_allocate_zeroed(arena, sizeof(ParameterDecl));
            memcpy(cp, p, sizeof(ParameterDecl));
            cp->next = NULL;
            cp->resolved_symbol = NULL;
            cp->type_expr = ast_clone_type_expr(arena, p->type_expr);
            if (ptail == NULL) {
                dst->data.function.first_param = cp;
            } else {
                ptail->next = cp;
            }
            ptail = cp;
        }
        dst->data.function.return_type = ast_clone_type_expr(arena, src->data.function.return_type);
        dst->data.function.body = ast_clone_statement(arena, src->data.function.body);
    } else if (src->kind == DECL_VARIABLE) {
        dst->data.variable.type_expr = ast_clone_type_expr(arena, src->data.variable.type_expr);
        dst->data.variable.align_expr = ast_clone_expression(arena, src->data.variable.align_expr);
        dst->data.variable.initializer = ast_clone_expression(arena, src->data.variable.initializer);
    } else if (src->kind == DECL_TYPE_ALIAS) {
        dst->data.type_alias.aliased_type = ast_clone_type_expr(arena, src->data.type_alias.aliased_type);
    }
    return dst;
}
