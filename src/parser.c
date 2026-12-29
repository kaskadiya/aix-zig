#include "parser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --------------------------------------------------------------------------
 * Forward declarations
 * -------------------------------------------------------------------------- */

static TypeExpression *parse_type_expression(Parser *parser);
static Expression *parse_expression(Parser *parser);
static Statement *parse_statement(Parser *parser);
static Statement *parse_block(Parser *parser);
static Statement *parse_for_statement(Parser *parser, SourceLocation loc, StringSlice label);
static Declaration *parse_top_level_declaration(Parser *parser);

/* --------------------------------------------------------------------------
 * Token stream utilities
 * -------------------------------------------------------------------------- */

static void advance_token(Parser *parser) {
    if (parser->has_next) {
        parser->current = parser->next;
        parser->has_next = BOOL_FALSE;
    } else {
        parser->current = lexer_next_token(parser->lexer);
    }
}

static Token peek_next_token(Parser *parser) {
    if (!parser->has_next) {
        parser->next = lexer_next_token(parser->lexer);
        parser->has_next = BOOL_TRUE;
    }
    return parser->next;
}

static bool_c89 check_token(const Parser *parser, TokenKind kind) {
    return parser->current.kind == kind;
}

static bool_c89 match_token(Parser *parser, TokenKind kind) {
    if (parser->current.kind == kind) {
        advance_token(parser);
        return BOOL_TRUE;
    }
    return BOOL_FALSE;
}

static bool_c89 expect_token(Parser *parser, TokenKind kind, const char *context_msg) {
    if (parser->current.kind == kind) {
        advance_token(parser);
        return BOOL_TRUE;
    }
    diagnostic_report_error_with_detail(parser->diagnostics,
                                        parser->current.location,
                                        context_msg,
                                        token_kind_name(parser->current.kind));
    return BOOL_FALSE;
}

void parser_initialize(Parser *parser,
                       Lexer *lexer,
                       MemoryArena *arena,
                       DiagnosticContext *diagnostics) {
    parser->lexer = lexer;
    parser->arena = arena;
    parser->diagnostics = diagnostics;
    parser->has_next = BOOL_FALSE;
    parser->current = lexer_next_token(lexer);
}

/* --------------------------------------------------------------------------
 * Literal decoding helpers (strict ANSI C89, 64-bit safe)
 * -------------------------------------------------------------------------- */

static void parse_integer_value_64(Parser *parser,
                                   Token tok,
                                   uint32_t_c89 *out_hi,
                                   uint32_t_c89 *out_lo) {
    const char *p = tok.lexeme.data;
    const char *end = tok.lexeme.data + tok.lexeme.length;
    uint32_t_c89 base = 10U;
    uint32_t_c89 hi = 0U;
    uint32_t_c89 lo = 0U;

    if (tok.lexeme.length >= 2U && p[0] == '0') {
        if (p[1] == 'x' || p[1] == 'X') {
            base = 16U;
            p += 2;
        } else if (p[1] == 'b' || p[1] == 'B') {
            base = 2U;
            p += 2;
        } else if (p[1] == 'o' || p[1] == 'O') {
            base = 8U;
            p += 2;
        }
    }

    while (p < end) {
        char ch = *p++;
        uint32_t_c89 digit = 0U;
        uint32_t_c89 lo_low16;
        uint32_t_c89 lo_high16;
        uint32_t_c89 prod_low;
        uint32_t_c89 prod_mid;
        uint32_t_c89 carry;

        if (ch == '_') {
            continue;
        }
        if (ch >= '0' && ch <= '9') {
            digit = (uint32_t_c89)(ch - '0');
        } else if (ch >= 'a' && ch <= 'f') {
            digit = (uint32_t_c89)(10 + (ch - 'a'));
        } else if (ch >= 'A' && ch <= 'F') {
            digit = (uint32_t_c89)(10 + (ch - 'A'));
        } else {
            diagnostic_report_error_with_slice(parser->diagnostics, tok.location,
                                               "invalid digit in integer literal",
                                               tok.lexeme);
            *out_hi = 0U;
            *out_lo = 0U;
            return;
        }
        if (digit >= base) {
            diagnostic_report_error_with_slice(parser->diagnostics, tok.location,
                                               "digit out of range for integer literal base",
                                               tok.lexeme);
            *out_hi = 0U;
            *out_lo = 0U;
            return;
        }

        /* 64-bit multiply-accumulate: (hi:lo) = (hi:lo) * base + digit */
        lo_low16 = lo & 0xFFFFU;
        lo_high16 = (lo >> 16) & 0xFFFFU;
        prod_low = lo_low16 * base + digit;
        prod_mid = lo_high16 * base + (prod_low >> 16);
        carry = prod_mid >> 16;
        lo = ((prod_mid & 0xFFFFU) << 16) | (prod_low & 0xFFFFU);
        hi = hi * base + carry;
    }

    *out_hi = hi;
    *out_lo = lo;
}

static double parse_float_value(Token tok) {
    char buf[128];
    size_t i;
    size_t j = 0U;

    for (i = 0U; i < tok.lexeme.length && j + 1U < sizeof(buf); i += 1U) {
        if (tok.lexeme.data[i] != '_') {
            buf[j++] = tok.lexeme.data[i];
        }
    }
    buf[j] = '\0';
    return strtod(buf, NULL);
}

static int hex_digit_value(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
    if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
    return -1;
}

static uint8_t_c89 decode_escape_sequence(Parser *parser,
                                          const char **cursor,
                                          const char *end,
                                          SourceLocation loc) {
    char ch;

    if (*cursor >= end) {
        diagnostic_report_error(parser->diagnostics, loc, "incomplete escape sequence");
        return 0;
    }
    ch = *(*cursor)++;
    switch (ch) {
        case 'n':  return (uint8_t_c89)'\n';
        case 'r':  return (uint8_t_c89)'\r';
        case 't':  return (uint8_t_c89)'\t';
        case '\\': return (uint8_t_c89)'\\';
        case '\'': return (uint8_t_c89)'\'';
        case '"':  return (uint8_t_c89)'"';
        case '0':  return (uint8_t_c89)'\0';
        case 'x': {
            int hi, lo;
            if (*cursor + 2 > end) {
                diagnostic_report_error(parser->diagnostics, loc, "incomplete hex escape");
                return 0;
            }
            hi = hex_digit_value((*cursor)[0]);
            lo = hex_digit_value((*cursor)[1]);
            *cursor += 2;
            if (hi < 0 || lo < 0) {
                diagnostic_report_error(parser->diagnostics, loc, "invalid hex escape");
                return 0;
            }
            return (uint8_t_c89)((hi << 4) | lo);
        }
        default:
            diagnostic_report_error(parser->diagnostics, loc, "unsupported escape sequence");
            return (uint8_t_c89)ch;
    }
}

static void decode_string_literal(Parser *parser,
                                  Token tok,
                                  const char **out_bytes,
                                  size_t *out_length) {
    const char *p = tok.lexeme.data + 1;
    const char *end = tok.lexeme.data + tok.lexeme.length - 1;
    char *buffer;
    size_t length = 0;

    buffer = (char *)memory_arena_allocate(parser->arena, tok.lexeme.length + 1U);
    while (p < end) {
        char ch = *p++;
        if (ch == '\\') {
            buffer[length++] = (char)decode_escape_sequence(parser, &p, end, tok.location);
        } else {
            buffer[length++] = ch;
        }
    }
    buffer[length] = '\0';
    *out_bytes = buffer;
    *out_length = length;
}

static uint8_t_c89 decode_character_literal(Parser *parser, Token tok) {
    const char *p = tok.lexeme.data + 1;
    const char *end = tok.lexeme.data + tok.lexeme.length - 1;

    if (p >= end) {
        diagnostic_report_error(parser->diagnostics, tok.location, "empty character literal");
        return 0;
    }
    if (*p == '\\') {
        p += 1;
        return decode_escape_sequence(parser, &p, end, tok.location);
    }
    return (uint8_t_c89)(*p);
}

/* --------------------------------------------------------------------------
 * Type expression parsing
 * -------------------------------------------------------------------------- */

static bool_c89 is_struct_member_decl_start(const Parser *parser) {
    return check_token(parser, TOKEN_KEYWORD_PUB) ||
           check_token(parser, TOKEN_KEYWORD_FN) ||
           check_token(parser, TOKEN_KEYWORD_CONST) ||
           check_token(parser, TOKEN_KEYWORD_VAR) ||
           check_token(parser, TOKEN_KEYWORD_EXPORT) ||
           check_token(parser, TOKEN_KEYWORD_EXTERN);
}

static TypeExpression *parse_struct_type(Parser *parser,
                                         bool_c89 is_extern,
                                         bool_c89 is_packed,
                                         SourceLocation loc) {
    TypeExpression *type_expr;
    StructFieldDecl *field_tail = NULL;
    Declaration *decl_tail = NULL;

    type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
    type_expr->kind = TYPE_EXPR_STRUCT;
    type_expr->location = loc;
    type_expr->data.struct_type.is_extern = is_extern;
    type_expr->data.struct_type.is_packed = is_packed;

    expect_token(parser, TOKEN_LEFT_BRACE, "expected '{' to begin struct definition");
    while (!check_token(parser, TOKEN_RIGHT_BRACE) && !check_token(parser, TOKEN_END_OF_FILE)) {
        if (is_struct_member_decl_start(parser)) {
            Declaration *member_decl = parse_top_level_declaration(parser);
            if (member_decl != NULL) {
                if (decl_tail == NULL) {
                    type_expr->data.struct_type.first_decl = member_decl;
                } else {
                    decl_tail->next = member_decl;
                }
                decl_tail = member_decl;
            }
            continue;
        }

        {
            StructFieldDecl *field;
            Token name_tok = parser->current;

            field = (StructFieldDecl *)memory_arena_allocate_zeroed(parser->arena, sizeof(StructFieldDecl));
            field->location = name_tok.location;

            /* Named field (name: Type [align(N)]) vs tuple field (Type) */
            if (check_token(parser, TOKEN_IDENTIFIER) && peek_next_token(parser).kind == TOKEN_COLON) {
                advance_token(parser);
                advance_token(parser);
                field->name = name_tok.lexeme;
                field->type_expr = parse_type_expression(parser);
                if (match_token(parser, TOKEN_KEYWORD_ALIGN)) {
                    expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'align'");
                    field->align_expr = parse_expression(parser);
                    expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after alignment");
                }
            } else {
                char idx_buf[16];
                sprintf(idx_buf, "%lu", (unsigned long)type_expr->data.struct_type.field_count);
                field->name.data = memory_arena_duplicate_string(parser->arena, idx_buf, strlen(idx_buf));
                field->name.length = strlen(idx_buf);
                field->type_expr = parse_type_expression(parser);
                type_expr->data.struct_type.is_tuple = BOOL_TRUE;
            }

            if (field_tail == NULL) {
                type_expr->data.struct_type.first_field = field;
            } else {
                field_tail->next = field;
            }
            field_tail = field;
            type_expr->data.struct_type.field_count += 1U;

            match_token(parser, TOKEN_COMMA);
        }
    }
    expect_token(parser, TOKEN_RIGHT_BRACE, "expected '}' to close struct definition");
    return type_expr;
}

static TypeExpression *parse_union_type(Parser *parser,
                                        bool_c89 is_extern,
                                        SourceLocation loc) {
    TypeExpression *type_expr;
    StructFieldDecl *field_tail = NULL;

    type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
    type_expr->kind = TYPE_EXPR_UNION;
    type_expr->location = loc;
    type_expr->data.union_type.is_extern = is_extern;

    if (match_token(parser, TOKEN_LEFT_PAREN)) {
        if (match_token(parser, TOKEN_KEYWORD_ENUM)) {
            type_expr->data.union_type.is_tagged_enum = BOOL_TRUE;
        } else {
            type_expr->data.union_type.is_tagged_enum = BOOL_TRUE;
            type_expr->data.union_type.tag_enum_type = parse_type_expression(parser);
        }
        expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after union tag");
    }

    expect_token(parser, TOKEN_LEFT_BRACE, "expected '{' to begin union definition");
    while (!check_token(parser, TOKEN_RIGHT_BRACE) && !check_token(parser, TOKEN_END_OF_FILE)) {
        StructFieldDecl *field;
        Token name_tok = parser->current;

        if (!expect_token(parser, TOKEN_IDENTIFIER, "expected union field name")) {
            break;
        }
        field = (StructFieldDecl *)memory_arena_allocate_zeroed(parser->arena, sizeof(StructFieldDecl));
        field->name = name_tok.lexeme;
        field->location = name_tok.location;

        if (match_token(parser, TOKEN_COLON)) {
            field->type_expr = parse_type_expression(parser);
        } else {
            /* Void payload shorthand in union(enum): none, */
            TypeExpression *vt;
            vt = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
            vt->kind = TYPE_EXPR_NAMED;
            vt->location = name_tok.location;
            vt->data.named.name.data = "void";
            vt->data.named.name.length = 4U;
            field->type_expr = vt;
        }

        if (field_tail == NULL) {
            type_expr->data.union_type.first_field = field;
        } else {
            field_tail->next = field;
        }
        field_tail = field;
        type_expr->data.union_type.field_count += 1U;

        if (!match_token(parser, TOKEN_COMMA)) {
            break;
        }
    }
    expect_token(parser, TOKEN_RIGHT_BRACE, "expected '}' to close union definition");
    return type_expr;
}

static TypeExpression *parse_enum_type(Parser *parser, SourceLocation loc) {
    TypeExpression *type_expr;
    EnumVariantDecl *tail = NULL;

    type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
    type_expr->kind = TYPE_EXPR_ENUM;
    type_expr->location = loc;

    if (match_token(parser, TOKEN_LEFT_PAREN)) {
        type_expr->data.enum_type.backing_type = parse_type_expression(parser);
        expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after enum backing type");
    }

    expect_token(parser, TOKEN_LEFT_BRACE, "expected '{' to begin enum definition");
    while (!check_token(parser, TOKEN_RIGHT_BRACE) && !check_token(parser, TOKEN_END_OF_FILE)) {
        EnumVariantDecl *variant;
        Token name_tok = parser->current;

        if (!expect_token(parser, TOKEN_IDENTIFIER, "expected enum variant name")) {
            break;
        }
        variant = (EnumVariantDecl *)memory_arena_allocate_zeroed(parser->arena, sizeof(EnumVariantDecl));
        variant->name = name_tok.lexeme;
        variant->location = name_tok.location;

        if (match_token(parser, TOKEN_EQUAL)) {
            variant->value_expr = parse_expression(parser);
        }

        if (tail == NULL) {
            type_expr->data.enum_type.first_variant = variant;
        } else {
            tail->next = variant;
        }
        tail = variant;
        type_expr->data.enum_type.variant_count += 1U;

        if (!match_token(parser, TOKEN_COMMA)) {
            break;
        }
    }
    expect_token(parser, TOKEN_RIGHT_BRACE, "expected '}' to close enum definition");
    return type_expr;
}

static TypeExpression *parse_error_set_type(Parser *parser, SourceLocation loc) {
    TypeExpression *type_expr;
    EnumVariantDecl *tail = NULL;

    type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
    type_expr->kind = TYPE_EXPR_ERROR_SET;
    type_expr->location = loc;

    expect_token(parser, TOKEN_LEFT_BRACE, "expected '{' after 'error'");
    while (!check_token(parser, TOKEN_RIGHT_BRACE) && !check_token(parser, TOKEN_END_OF_FILE)) {
        EnumVariantDecl *err_item;
        Token name_tok = parser->current;

        if (!expect_token(parser, TOKEN_IDENTIFIER, "expected error name")) {
            break;
        }
        err_item = (EnumVariantDecl *)memory_arena_allocate_zeroed(parser->arena, sizeof(EnumVariantDecl));
        err_item->name = name_tok.lexeme;
        err_item->location = name_tok.location;

        if (tail == NULL) {
            type_expr->data.error_set.first_error = err_item;
        } else {
            tail->next = err_item;
        }
        tail = err_item;
        type_expr->data.error_set.error_count += 1U;

        if (!match_token(parser, TOKEN_COMMA)) {
            break;
        }
    }
    expect_token(parser, TOKEN_RIGHT_BRACE, "expected '}' to close error set");
    return type_expr;
}

static TypeExpression *parse_function_type(Parser *parser, SourceLocation loc) {
    TypeExpression *type_expr;
    TypeListItem *tail = NULL;

    type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
    type_expr->kind = TYPE_EXPR_FUNCTION;
    type_expr->location = loc;

    expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'fn' in function type");
    while (!check_token(parser, TOKEN_RIGHT_PAREN) && !check_token(parser, TOKEN_END_OF_FILE)) {
        TypeListItem *item;
        if (check_token(parser, TOKEN_IDENTIFIER) && peek_next_token(parser).kind == TOKEN_COLON) {
            advance_token(parser);
            advance_token(parser);
        }
        item = (TypeListItem *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeListItem));
        item->type_expr = parse_type_expression(parser);
        if (tail == NULL) {
            type_expr->data.function_type.first_param_type = item;
        } else {
            tail->next = item;
        }
        tail = item;
        type_expr->data.function_type.param_count += 1U;

        if (!match_token(parser, TOKEN_COMMA)) {
            break;
        }
    }
    expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' in function type");

    if (match_token(parser, TOKEN_KEYWORD_CALLCONV)) {
        expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'callconv'");
        (void)parse_expression(parser);
        expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after calling convention");
    }
    if (match_token(parser, TOKEN_KEYWORD_LINKSECTION)) {
        expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'linksection'");
        (void)parse_expression(parser);
        expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after linksection");
    }

    type_expr->data.function_type.return_type = parse_type_expression(parser);
    return type_expr;
}

static TypeExpression *parse_opaque_type(Parser *parser, SourceLocation loc) {
    TypeExpression *type_expr;
    Declaration *decl_tail = NULL;

    type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
    type_expr->kind = TYPE_EXPR_OPAQUE;
    type_expr->location = loc;

    expect_token(parser, TOKEN_LEFT_BRACE, "expected '{' after 'opaque'");
    while (!check_token(parser, TOKEN_RIGHT_BRACE) && !check_token(parser, TOKEN_END_OF_FILE)) {
        Declaration *member_decl = parse_top_level_declaration(parser);
        if (member_decl != NULL) {
            if (decl_tail == NULL) type_expr->data.opaque_type.first_decl = member_decl;
            else decl_tail->next = member_decl;
            decl_tail = member_decl;
        }
    }
    expect_token(parser, TOKEN_RIGHT_BRACE, "expected '}' to close opaque definition");
    return type_expr;
}

static void parse_pointer_qualifiers(Parser *parser,
                                     bool_c89 *out_const,
                                     bool_c89 *out_volatile,
                                     Expression **out_align) {
    for (;;) {
        if (match_token(parser, TOKEN_KEYWORD_CONST)) {
            *out_const = BOOL_TRUE;
        } else if (match_token(parser, TOKEN_KEYWORD_VOLATILE)) {
            *out_volatile = BOOL_TRUE;
        } else if (match_token(parser, TOKEN_KEYWORD_ALLOWZERO)) {
            /* accepted */
        } else if (match_token(parser, TOKEN_KEYWORD_ALIGN)) {
            expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'align'");
            *out_align = parse_expression(parser);
            expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after alignment");
        } else {
            break;
        }
    }
}

static TypeExpression *parse_primary_type_expression(Parser *parser) {
    SourceLocation loc = parser->current.location;
    TypeExpression *type_expr;

    if (match_token(parser, TOKEN_QUESTION)) {
        type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
        type_expr->kind = TYPE_EXPR_OPTIONAL;
        type_expr->location = loc;
        type_expr->data.optional_type.child_type = parse_type_expression(parser);
        return type_expr;
    }

    if (match_token(parser, TOKEN_BANG)) {
        type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
        type_expr->kind = TYPE_EXPR_ERROR_UNION;
        type_expr->location = loc;
        type_expr->data.error_union.error_set_type = NULL;
        type_expr->data.error_union.payload_type = parse_type_expression(parser);
        return type_expr;
    }

    if (match_token(parser, TOKEN_ASTERISK)) {
        type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
        type_expr->kind = TYPE_EXPR_POINTER;
        type_expr->location = loc;
        type_expr->data.pointer.pointer_kind = POINTER_SINGLE;
        parse_pointer_qualifiers(parser,
                                 &type_expr->data.pointer.is_const,
                                 &type_expr->data.pointer.is_volatile,
                                 &type_expr->data.pointer.align_expr);
        type_expr->data.pointer.element_type = parse_type_expression(parser);
        return type_expr;
    }

    if (match_token(parser, TOKEN_LEFT_BRACKET)) {
        if (match_token(parser, TOKEN_RIGHT_BRACKET)) {
            type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
            type_expr->kind = TYPE_EXPR_SLICE;
            type_expr->location = loc;
            if (match_token(parser, TOKEN_KEYWORD_CONST)) {
                type_expr->data.slice.is_const = BOOL_TRUE;
            }
            type_expr->data.slice.element_type = parse_type_expression(parser);
            return type_expr;
        }

        /* Sentinel-terminated slice: [:0]const u8 */
        if (match_token(parser, TOKEN_COLON)) {
            if (check_token(parser, TOKEN_INTEGER_LITERAL) &&
                string_slice_equals_cstr(parser->current.lexeme, "0")) {
                advance_token(parser);
            } else {
                diagnostic_report_error(parser->diagnostics, parser->current.location,
                                        "only ':0' sentinel is currently supported");
                advance_token(parser);
            }
            expect_token(parser, TOKEN_RIGHT_BRACKET, "expected ']' in sentinel slice type");
            type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
            type_expr->kind = TYPE_EXPR_SLICE;
            type_expr->location = loc;
            type_expr->data.slice.has_zero_sentinel = BOOL_TRUE;
            if (match_token(parser, TOKEN_KEYWORD_CONST)) {
                type_expr->data.slice.is_const = BOOL_TRUE;
            }
            type_expr->data.slice.element_type = parse_type_expression(parser);
            return type_expr;
        }

        if (match_token(parser, TOKEN_ASTERISK)) {
            PointerKind pkind = POINTER_MANY;
            bool_c89 has_zero_sentinel = BOOL_FALSE;

            if (check_token(parser, TOKEN_IDENTIFIER) &&
                string_slice_equals_cstr(parser->current.lexeme, "c")) {
                pkind = POINTER_C;
                advance_token(parser);
            } else if (match_token(parser, TOKEN_COLON)) {
                if (check_token(parser, TOKEN_INTEGER_LITERAL) &&
                    string_slice_equals_cstr(parser->current.lexeme, "0")) {
                    has_zero_sentinel = BOOL_TRUE;
                    advance_token(parser);
                } else {
                    diagnostic_report_error(parser->diagnostics, parser->current.location,
                                            "only ':0' sentinel is currently supported");
                    advance_token(parser);
                }
            }
            expect_token(parser, TOKEN_RIGHT_BRACKET, "expected ']' in pointer type");

            type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
            type_expr->kind = TYPE_EXPR_POINTER;
            type_expr->location = loc;
            type_expr->data.pointer.pointer_kind = pkind;
            type_expr->data.pointer.has_zero_sentinel = has_zero_sentinel;
            parse_pointer_qualifiers(parser,
                                     &type_expr->data.pointer.is_const,
                                     &type_expr->data.pointer.is_volatile,
                                     &type_expr->data.pointer.align_expr);
            type_expr->data.pointer.element_type = parse_type_expression(parser);
            return type_expr;
        }

        type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
        type_expr->kind = TYPE_EXPR_ARRAY;
        type_expr->location = loc;
        type_expr->data.array.length_expr = parse_expression(parser);
        if (match_token(parser, TOKEN_COLON)) {
            if (check_token(parser, TOKEN_INTEGER_LITERAL) &&
                string_slice_equals_cstr(parser->current.lexeme, "0")) {
                type_expr->data.array.has_zero_sentinel = BOOL_TRUE;
                advance_token(parser);
            } else {
                diagnostic_report_error(parser->diagnostics, parser->current.location,
                                        "only ':0' sentinel is currently supported");
                advance_token(parser);
            }
        }
        expect_token(parser, TOKEN_RIGHT_BRACKET, "expected ']' in array type");
        type_expr->data.array.element_type = parse_type_expression(parser);
        return type_expr;
    }

    if (match_token(parser, TOKEN_KEYWORD_EXTERN)) {
        if (match_token(parser, TOKEN_KEYWORD_STRUCT)) {
            return parse_struct_type(parser, BOOL_TRUE, BOOL_FALSE, loc);
        }
        if (match_token(parser, TOKEN_KEYWORD_UNION)) {
            return parse_union_type(parser, BOOL_TRUE, loc);
        }
        diagnostic_report_error(parser->diagnostics, parser->current.location,
                                "expected 'struct' or 'union' after 'extern' in type expression");
    }

    if (match_token(parser, TOKEN_KEYWORD_PACKED)) {
        if (match_token(parser, TOKEN_KEYWORD_STRUCT)) {
            return parse_struct_type(parser, BOOL_FALSE, BOOL_TRUE, loc);
        }
        diagnostic_report_error(parser->diagnostics, parser->current.location,
                                "expected 'struct' after 'packed' in type expression");
    }

    if (match_token(parser, TOKEN_KEYWORD_STRUCT)) {
        return parse_struct_type(parser, BOOL_FALSE, BOOL_FALSE, loc);
    }

    if (match_token(parser, TOKEN_KEYWORD_UNION)) {
        return parse_union_type(parser, BOOL_FALSE, loc);
    }

    if (match_token(parser, TOKEN_KEYWORD_ENUM)) {
        return parse_enum_type(parser, loc);
    }

    if (match_token(parser, TOKEN_KEYWORD_OPAQUE)) {
        return parse_opaque_type(parser, loc);
    }

    if (match_token(parser, TOKEN_KEYWORD_ERROR)) {
        return parse_error_set_type(parser, loc);
    }

    if (match_token(parser, TOKEN_KEYWORD_FN)) {
        return parse_function_type(parser, loc);
    }

    if (match_token(parser, TOKEN_KEYWORD_ANYTYPE)) {
        type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
        type_expr->kind = TYPE_EXPR_ANYTYPE;
        type_expr->location = loc;
        return type_expr;
    }

    if (check_token(parser, TOKEN_BUILTIN_IDENTIFIER)) {
        Token btok = parser->current;
        if (string_slice_equals_cstr(btok.lexeme, "@This")) {
            advance_token(parser);
            expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after '@This'");
            expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after '@This('");
            type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
            type_expr->kind = TYPE_EXPR_THIS;
            type_expr->location = btok.location;
            return type_expr;
        }
        if (string_slice_equals_cstr(btok.lexeme, "@TypeOf")) {
            advance_token(parser);
            expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after '@TypeOf'");
            type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
            type_expr->kind = TYPE_EXPR_TYPEOF;
            type_expr->location = btok.location;
            type_expr->data.typeof_type.target_expr = parse_expression(parser);
            expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after '@TypeOf'");
            return type_expr;
        }
        if (string_slice_equals_cstr(btok.lexeme, "@Vector")) {
            advance_token(parser);
            expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after '@Vector'");
            type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
            type_expr->kind = TYPE_EXPR_VECTOR;
            type_expr->location = btok.location;
            type_expr->data.array.length_expr = parse_expression(parser);
            expect_token(parser, TOKEN_COMMA, "expected ',' in '@Vector(len, T)'");
            type_expr->data.array.element_type = parse_type_expression(parser);
            expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after '@Vector'");
            return type_expr;
        }
        if (string_slice_equals_cstr(btok.lexeme, "@Type")) {
            advance_token(parser);
            expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after '@Type'");
            type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
            type_expr->kind = TYPE_EXPR_SYNTH_TYPE;
            type_expr->location = btok.location;
            type_expr->data.typeof_type.target_expr = parse_expression(parser);
            expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after '@Type'");
            return type_expr;
        }
    }

    if (check_token(parser, TOKEN_IDENTIFIER)) {
        Token tok = parser->current;
        advance_token(parser);

        if (string_slice_equals_cstr(tok.lexeme, "i0")) {
            diagnostic_report_error(parser->diagnostics, tok.location,
                                    "type 'i0' was removed in Zig 0.17");
        }

        /* Qualified type: module.TypeName or module.submod.TypeName */
        if (match_token(parser, TOKEN_PERIOD)) {
            Token sub_tok = parser->current;
            expect_token(parser, TOKEN_IDENTIFIER, "expected type name after '.'");
            type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
            type_expr->kind = TYPE_EXPR_QUALIFIED;
            type_expr->location = tok.location;
            type_expr->data.qualified.base_module = NULL;
            type_expr->data.qualified.module_name = tok.lexeme;
            type_expr->data.qualified.type_name = sub_tok.lexeme;
            while (match_token(parser, TOKEN_PERIOD)) {
                Token next_tok = parser->current;
                TypeExpression *outer;
                expect_token(parser, TOKEN_IDENTIFIER, "expected type name after '.'");
                outer = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
                outer->kind = TYPE_EXPR_QUALIFIED;
                outer->location = tok.location;
                outer->data.qualified.base_module = type_expr;
                outer->data.qualified.type_name = next_tok.lexeme;
                type_expr = outer;
            }
            /* Qualified generic type instantiation: mod.submod.ArrayList(i32) */
            if (match_token(parser, TOKEN_LEFT_PAREN)) {
                TypeExpression *call_te;
                TypeExpression *mod_te;
                ExpressionListItem *tail = NULL;
                if (type_expr->data.qualified.base_module != NULL) {
                    mod_te = type_expr->data.qualified.base_module;
                } else {
                    mod_te = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
                    mod_te->kind = TYPE_EXPR_NAMED;
                    mod_te->location = tok.location;
                    mod_te->data.named.name = type_expr->data.qualified.module_name;
                }
                call_te = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
                call_te->kind = TYPE_EXPR_CALL;
                call_te->location = tok.location;
                call_te->data.type_call.callee_module = mod_te;
                call_te->data.type_call.callee_name = type_expr->data.qualified.type_name;
                while (!check_token(parser, TOKEN_RIGHT_PAREN) && !check_token(parser, TOKEN_END_OF_FILE)) {
                    ExpressionListItem *item;
                    item = (ExpressionListItem *)memory_arena_allocate_zeroed(parser->arena, sizeof(ExpressionListItem));
                    item->expression = parse_expression(parser);
                    if (tail == NULL) {
                        call_te->data.type_call.first_arg = item;
                    } else {
                        tail->next = item;
                    }
                    tail = item;
                    call_te->data.type_call.arg_count += 1U;
                    if (!match_token(parser, TOKEN_COMMA)) {
                        break;
                    }
                }
                expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after generic type arguments");
                return call_te;
            }
            return type_expr;
        }

        /* Generic type instantiation: Pair(i32) */
        if (match_token(parser, TOKEN_LEFT_PAREN)) {
            ExpressionListItem *tail = NULL;
            type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
            type_expr->kind = TYPE_EXPR_CALL;
            type_expr->location = tok.location;
            type_expr->data.type_call.callee_name = tok.lexeme;

            while (!check_token(parser, TOKEN_RIGHT_PAREN) && !check_token(parser, TOKEN_END_OF_FILE)) {
                ExpressionListItem *item;
                item = (ExpressionListItem *)memory_arena_allocate_zeroed(parser->arena, sizeof(ExpressionListItem));
                item->expression = parse_expression(parser);
                if (tail == NULL) {
                    type_expr->data.type_call.first_arg = item;
                } else {
                    tail->next = item;
                }
                tail = item;
                type_expr->data.type_call.arg_count += 1U;
                if (!match_token(parser, TOKEN_COMMA)) {
                    break;
                }
            }
            expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after generic type arguments");
            return type_expr;
        }

        type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
        type_expr->kind = TYPE_EXPR_NAMED;
        type_expr->location = tok.location;
        type_expr->data.named.name = tok.lexeme;
        return type_expr;
    }

    diagnostic_report_error_with_detail(parser->diagnostics,
                                        parser->current.location,
                                        "expected type expression, found",
                                        token_kind_name(parser->current.kind));
    type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
    type_expr->kind = TYPE_EXPR_NAMED;
    type_expr->location = loc;
    type_expr->data.named.name.data = "void";
    type_expr->data.named.name.length = 4U;
    return type_expr;
}

static TypeExpression *parse_type_expression(Parser *parser) {
    TypeExpression *base = parse_primary_type_expression(parser);

    /* Error set merging: ErrorA || ErrorB */
    while (match_token(parser, TOKEN_PIPE_PIPE)) {
        (void)parse_primary_type_expression(parser);
    }

    if (match_token(parser, TOKEN_BANG)) {
        TypeExpression *eu;
        eu = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
        eu->kind = TYPE_EXPR_ERROR_UNION;
        eu->location = base->location;
        eu->data.error_union.error_set_type = base;
        eu->data.error_union.payload_type = parse_type_expression(parser);
        return eu;
    }

    return base;
}

/* --------------------------------------------------------------------------
 * Expression parsing
 * -------------------------------------------------------------------------- */

static Expression *parse_brace_initializer(Parser *parser,
                                           TypeExpression *type_expr,
                                           SourceLocation loc) {
    Expression *expr;

    expect_token(parser, TOKEN_LEFT_BRACE, "expected '{' for initializer");

    if (check_token(parser, TOKEN_PERIOD) && peek_next_token(parser).kind == TOKEN_IDENTIFIER) {
        FieldInitializer *tail = NULL;
        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_STRUCT_INITIALIZER;
        expr->location = loc;
        expr->data.struct_init.type_expr = type_expr;

        while (!check_token(parser, TOKEN_RIGHT_BRACE) && !check_token(parser, TOKEN_END_OF_FILE)) {
            FieldInitializer *field;
            Token name_tok;

            expect_token(parser, TOKEN_PERIOD, "expected '.' before field name in initializer");
            name_tok = parser->current;
            if (!expect_token(parser, TOKEN_IDENTIFIER, "expected field name")) {
                break;
            }
            expect_token(parser, TOKEN_EQUAL, "expected '=' after field name");

            field = (FieldInitializer *)memory_arena_allocate_zeroed(parser->arena, sizeof(FieldInitializer));
            field->field_name = name_tok.lexeme;
            field->location = name_tok.location;
            field->value = parse_expression(parser);

            if (tail == NULL) {
                expr->data.struct_init.first_field = field;
            } else {
                tail->next = field;
            }
            tail = field;
            expr->data.struct_init.field_count += 1U;

            if (!match_token(parser, TOKEN_COMMA)) {
                break;
            }
        }
        expect_token(parser, TOKEN_RIGHT_BRACE, "expected '}' to close initializer");
        return expr;
    }

    {
        ExpressionListItem *tail = NULL;
        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_ARRAY_INITIALIZER;
        expr->location = loc;
        expr->data.array_init.type_expr = type_expr;

        while (!check_token(parser, TOKEN_RIGHT_BRACE) && !check_token(parser, TOKEN_END_OF_FILE)) {
            ExpressionListItem *item;
            item = (ExpressionListItem *)memory_arena_allocate_zeroed(parser->arena, sizeof(ExpressionListItem));
            item->expression = parse_expression(parser);
            if (tail == NULL) {
                expr->data.array_init.first_elem = item;
            } else {
                tail->next = item;
            }
            tail = item;
            expr->data.array_init.elem_count += 1U;

            if (!match_token(parser, TOKEN_COMMA)) {
                break;
            }
        }
        expect_token(parser, TOKEN_RIGHT_BRACE, "expected '}' to close initializer");
        return expr;
    }
}

static bool_c89 builtin_takes_first_type_arg(StringSlice name) {
    return string_slice_equals_cstr(name, "@as") ||
           string_slice_equals_cstr(name, "@sizeOf") ||
           string_slice_equals_cstr(name, "@bitSizeOf") ||
           string_slice_equals_cstr(name, "@alignOf") ||
           string_slice_equals_cstr(name, "@offsetOf") ||
           string_slice_equals_cstr(name, "@typeName") ||
           string_slice_equals_cstr(name, "@fromBackingInt") ||
           string_slice_equals_cstr(name, "@hasDecl") ||
           string_slice_equals_cstr(name, "@hasField") ||
           string_slice_equals_cstr(name, "@typeInfo");
}

static Expression *parse_inline_asm_expression(Parser *parser, SourceLocation loc) {
    Expression *expr;
    Expression *tmpl_expr;
    AsmOperand *out_tail = NULL;
    AsmOperand *in_tail = NULL;

    expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
    expr->kind = EXPR_INLINE_ASM;
    expr->location = loc;

    if (match_token(parser, TOKEN_KEYWORD_VOLATILE)) {
        expr->data.inline_asm.is_volatile = BOOL_TRUE;
    }

    expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'asm'");
    tmpl_expr = parse_expression(parser);
    if (tmpl_expr->kind == EXPR_STRING_LITERAL) {
        expr->data.inline_asm.template_bytes = tmpl_expr->data.string_literal.bytes;
        expr->data.inline_asm.template_length = tmpl_expr->data.string_literal.length;
    } else {
        diagnostic_report_error(parser->diagnostics, tmpl_expr->location,
                                "asm template must be a string literal");
    }

    /* Optional output operands: : [name] "=r" (-> Type | expr), ... */
    if (match_token(parser, TOKEN_COLON)) {
        while (check_token(parser, TOKEN_LEFT_BRACKET)) {
            AsmOperand *op;
            Token name_tok;
            const char *cbytes = "";
            size_t clen = 0U;

            advance_token(parser); /* '[' */
            name_tok = parser->current;
            expect_token(parser, TOKEN_IDENTIFIER, "expected asm output symbolic name");
            expect_token(parser, TOKEN_RIGHT_BRACKET, "expected ']' after asm symbolic name");

            if (check_token(parser, TOKEN_STRING_LITERAL)) {
                decode_string_literal(parser, parser->current, &cbytes, &clen);
                advance_token(parser);
            }

            op = (AsmOperand *)memory_arena_allocate_zeroed(parser->arena, sizeof(AsmOperand));
            op->symbolic_name = name_tok.lexeme;
            op->constraint.data = cbytes;
            op->constraint.length = clen;

            expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' for asm output binding");
            if (match_token(parser, TOKEN_ARROW)) {
                op->is_return_type = BOOL_TRUE;
                op->return_type_expr = parse_type_expression(parser);
            } else {
                op->operand_expr = parse_expression(parser);
            }
            expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after asm output binding");

            if (out_tail == NULL) expr->data.inline_asm.first_output = op;
            else out_tail->next = op;
            out_tail = op;

            if (!match_token(parser, TOKEN_COMMA)) {
                break;
            }
        }

        /* Optional input operands: : [name] "r" (expr), ... */
        if (match_token(parser, TOKEN_COLON)) {
            while (check_token(parser, TOKEN_LEFT_BRACKET)) {
                AsmOperand *op;
                Token name_tok;
                const char *cbytes = "";
                size_t clen = 0U;

                advance_token(parser); /* '[' */
                name_tok = parser->current;
                expect_token(parser, TOKEN_IDENTIFIER, "expected asm input symbolic name");
                expect_token(parser, TOKEN_RIGHT_BRACKET, "expected ']' after asm symbolic name");

                if (check_token(parser, TOKEN_STRING_LITERAL)) {
                    decode_string_literal(parser, parser->current, &cbytes, &clen);
                    advance_token(parser);
                }

                op = (AsmOperand *)memory_arena_allocate_zeroed(parser->arena, sizeof(AsmOperand));
                op->symbolic_name = name_tok.lexeme;
                op->constraint.data = cbytes;
                op->constraint.length = clen;

                expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' for asm input expression");
                op->operand_expr = parse_expression(parser);
                expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after asm input expression");

                if (in_tail == NULL) expr->data.inline_asm.first_input = op;
                else in_tail->next = op;
                in_tail = op;

                if (!match_token(parser, TOKEN_COMMA)) {
                    break;
                }
            }

            /* Optional clobbers: : .{ .memory = true } or : "memory" */
            if (match_token(parser, TOKEN_COLON)) {
                while (!check_token(parser, TOKEN_RIGHT_PAREN) && !check_token(parser, TOKEN_END_OF_FILE)) {
                    (void)parse_expression(parser);
                    if (!match_token(parser, TOKEN_COMMA)) {
                        break;
                    }
                }
            }
        }
    }

    expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' to close asm expression");
    return expr;
}

static Expression *parse_switch_expression(Parser *parser, SourceLocation loc) {
    Expression *expr;
    SwitchProng *prong_tail = NULL;

    expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
    expr->kind = EXPR_SWITCH;
    expr->location = loc;

    expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'switch'");
    expr->data.switch_expr.subject = parse_expression(parser);
    expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after switch subject");
    expect_token(parser, TOKEN_LEFT_BRACE, "expected '{' to begin switch prongs");

    while (!check_token(parser, TOKEN_RIGHT_BRACE) && !check_token(parser, TOKEN_END_OF_FILE)) {
        SwitchProng *prong;
        prong = (SwitchProng *)memory_arena_allocate_zeroed(parser->arena, sizeof(SwitchProng));
        prong->location = parser->current.location;

        if (match_token(parser, TOKEN_KEYWORD_ELSE)) {
            prong->is_else = BOOL_TRUE;
        } else {
            SwitchCaseItem *case_tail = NULL;
            for (;;) {
                SwitchCaseItem *item;
                item = (SwitchCaseItem *)memory_arena_allocate_zeroed(parser->arena, sizeof(SwitchCaseItem));
                item->low_expr = parse_expression(parser);
                if (match_token(parser, TOKEN_PERIOD_PERIOD_PERIOD)) {
                    item->high_expr = parse_expression(parser);
                }
                if (case_tail == NULL) {
                    prong->first_case = item;
                } else {
                    case_tail->next = item;
                }
                case_tail = item;
                if (!match_token(parser, TOKEN_COMMA)) {
                    break;
                }
            }
        }

        expect_token(parser, TOKEN_FAT_ARROW, "expected '=>' after switch case");
        if (match_token(parser, TOKEN_PIPE)) {
            Token cap_tok;
            if (match_token(parser, TOKEN_ASTERISK)) {
                prong->capture_is_ptr = BOOL_TRUE;
            }
            cap_tok = parser->current;
            expect_token(parser, TOKEN_IDENTIFIER, "expected switch capture identifier");
            expect_token(parser, TOKEN_PIPE, "expected '|' after switch capture");
            prong->has_capture = BOOL_TRUE;
            prong->capture_name = cap_tok.lexeme;
        }

        if (check_token(parser, TOKEN_LEFT_BRACE)) {
            prong->result_stmt = parse_block(parser);
        } else {
            prong->result_expr = parse_expression(parser);
        }

        if (prong_tail == NULL) {
            expr->data.switch_expr.first_prong = prong;
        } else {
            prong_tail->next = prong;
        }
        prong_tail = prong;

        match_token(parser, TOKEN_COMMA);
    }

    expect_token(parser, TOKEN_RIGHT_BRACE, "expected '}' to close switch");
    return expr;
}

static Expression *parse_primary_expression(Parser *parser) {
    Token tok = parser->current;
    Expression *expr;

    if (check_token(parser, TOKEN_INTEGER_LITERAL)) {
        advance_token(parser);
        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_INTEGER_LITERAL;
        expr->location = tok.location;
        parse_integer_value_64(parser, tok,
                               &expr->data.integer_literal.value_hi,
                               &expr->data.integer_literal.value_lo);
        return expr;
    }

    if (check_token(parser, TOKEN_FLOAT_LITERAL)) {
        advance_token(parser);
        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_FLOAT_LITERAL;
        expr->location = tok.location;
        expr->data.float_literal.value = parse_float_value(tok);
        return expr;
    }

    if (check_token(parser, TOKEN_CHARACTER_LITERAL)) {
        advance_token(parser);
        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_CHARACTER_LITERAL;
        expr->location = tok.location;
        expr->data.character_literal.value = decode_character_literal(parser, tok);
        return expr;
    }

    if (check_token(parser, TOKEN_STRING_LITERAL)) {
        advance_token(parser);
        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_STRING_LITERAL;
        expr->location = tok.location;
        decode_string_literal(parser, tok,
                              &expr->data.string_literal.bytes,
                              &expr->data.string_literal.length);
        return expr;
    }

    if (check_token(parser, TOKEN_MULTILINE_STRING_LINE)) {
        char *buf = NULL;
        size_t cap = 128U;
        size_t len = 0U;
        bool_c89 first = BOOL_TRUE;

        buf = (char *)memory_arena_allocate(parser->arena, cap);
        while (check_token(parser, TOKEN_MULTILINE_STRING_LINE)) {
            Token ltok = parser->current;
            size_t line_len = (ltok.lexeme.length >= 2U) ? (ltok.lexeme.length - 2U) : 0U;
            size_t needed = len + (first ? 0U : 1U) + line_len + 1U;
            if (needed > cap) {
                char *nbuf;
                while (cap < needed) cap *= 2U;
                nbuf = (char *)memory_arena_allocate(parser->arena, cap);
                if (len > 0U) memcpy(nbuf, buf, len);
                buf = nbuf;
            }
            if (!first) {
                buf[len++] = '\n';
            }
            if (line_len > 0U) {
                memcpy(buf + len, ltok.lexeme.data + 2, line_len);
                len += line_len;
            }
            first = BOOL_FALSE;
            advance_token(parser);
        }
        buf[len] = '\0';
        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_STRING_LITERAL;
        expr->location = tok.location;
        expr->data.string_literal.bytes = buf;
        expr->data.string_literal.length = len;
        return expr;
    }

    /* Type expression as value (for generic functions returning struct/union/enum) */
    if (check_token(parser, TOKEN_KEYWORD_STRUCT) ||
        check_token(parser, TOKEN_KEYWORD_UNION) ||
        check_token(parser, TOKEN_KEYWORD_ENUM)) {
        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_TYPE_LITERAL;
        expr->location = tok.location;
        expr->data.type_literal.type_expr = parse_type_expression(parser);
        return expr;
    }

    if (check_token(parser, TOKEN_KEYWORD_COMPTIME)) {
        advance_token(parser);
        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_COMPTIME;
        expr->location = tok.location;
        expr->data.unary.operand = parse_expression(parser);
        return expr;
    }

    if (check_token(parser, TOKEN_KEYWORD_ASM)) {
        advance_token(parser);
        return parse_inline_asm_expression(parser, tok.location);
    }

    if (check_token(parser, TOKEN_KEYWORD_UNREACHABLE)) {
        advance_token(parser);
        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_UNREACHABLE;
        expr->location = tok.location;
        return expr;
    }

    if (check_token(parser, TOKEN_KEYWORD_ERROR)) {
        Token err_tok;
        advance_token(parser);
        expect_token(parser, TOKEN_PERIOD, "expected '.' after 'error'");
        err_tok = parser->current;
        expect_token(parser, TOKEN_IDENTIFIER, "expected error name after 'error.'");
        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_ERROR_VALUE;
        expr->location = tok.location;
        expr->data.error_value.name = err_tok.lexeme;
        return expr;
    }

    if (check_token(parser, TOKEN_KEYWORD_SWITCH)) {
        advance_token(parser);
        return parse_switch_expression(parser, tok.location);
    }

    if (check_token(parser, TOKEN_KEYWORD_IF)) {
        advance_token(parser);
        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_IF;
        expr->location = tok.location;
        expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'if'");
        expr->data.if_expr.condition = parse_expression(parser);
        expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after if condition");
        if (match_token(parser, TOKEN_PIPE)) {
            Token cap = parser->current;
            expect_token(parser, TOKEN_IDENTIFIER, "expected capture identifier after '|'");
            expect_token(parser, TOKEN_PIPE, "expected '|' after capture identifier");
            expr->data.if_expr.has_capture = BOOL_TRUE;
            expr->data.if_expr.capture_name = cap.lexeme;
        }
        expr->data.if_expr.then_expr = parse_expression(parser);
        expect_token(parser, TOKEN_KEYWORD_ELSE, "expected 'else' in if expression");
        if (match_token(parser, TOKEN_PIPE)) {
            Token ecap = parser->current;
            expect_token(parser, TOKEN_IDENTIFIER, "expected else capture identifier after '|'");
            expect_token(parser, TOKEN_PIPE, "expected '|' after else capture identifier");
            expr->data.if_expr.has_else_capture = BOOL_TRUE;
            expr->data.if_expr.else_capture_name = ecap.lexeme;
        }
        expr->data.if_expr.else_expr = parse_expression(parser);
        return expr;
    }

    if (check_token(parser, TOKEN_BUILTIN_IDENTIFIER)) {
        ExpressionListItem *tail = NULL;
        advance_token(parser);

        if (string_slice_equals_cstr(tok.lexeme, "@intFromEnum") ||
            string_slice_equals_cstr(tok.lexeme, "@enumFromInt")) {
            diagnostic_report_error_with_slice(parser->diagnostics, tok.location,
                                               "builtin replaced in Zig 0.17 by @backingInt / @fromBackingInt",
                                               tok.lexeme);
        } else if (string_slice_equals_cstr(tok.lexeme, "@cImport")) {
            diagnostic_report_error(parser->diagnostics, tok.location,
                                    "builtin '@cImport' was removed in Zig 0.17");
        }

        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_BUILTIN_CALL;
        expr->location = tok.location;
        expr->data.builtin_call.builtin_name = tok.lexeme;

        expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after builtin identifier");
        if (!check_token(parser, TOKEN_RIGHT_PAREN)) {
            if (builtin_takes_first_type_arg(tok.lexeme)) {
                expr->data.builtin_call.type_arg = parse_type_expression(parser);
                match_token(parser, TOKEN_COMMA);
            }
            while (!check_token(parser, TOKEN_RIGHT_PAREN) && !check_token(parser, TOKEN_END_OF_FILE)) {
                ExpressionListItem *item;
                item = (ExpressionListItem *)memory_arena_allocate_zeroed(parser->arena, sizeof(ExpressionListItem));
                item->expression = parse_expression(parser);
                if (tail == NULL) {
                    expr->data.builtin_call.first_arg = item;
                } else {
                    tail->next = item;
                }
                tail = item;
                expr->data.builtin_call.arg_count += 1U;
                if (!match_token(parser, TOKEN_COMMA)) {
                    break;
                }
            }
        }
        expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after builtin arguments");
        return expr;
    }

    if (check_token(parser, TOKEN_PERIOD)) {
        advance_token(parser);
        if (check_token(parser, TOKEN_LEFT_BRACE)) {
            return parse_brace_initializer(parser, NULL, tok.location);
        }
        if (check_token(parser, TOKEN_IDENTIFIER)) {
            Token enum_tok = parser->current;
            advance_token(parser);
            expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
            expr->kind = EXPR_ENUM_LITERAL;
            expr->location = tok.location;
            expr->data.enum_literal.name = enum_tok.lexeme;
            return expr;
        }
        diagnostic_report_error(parser->diagnostics, parser->current.location,
                                "expected identifier or '{' after '.'");
    }

    if (check_token(parser, TOKEN_LEFT_BRACKET)) {
        TypeExpression *arr_type = parse_type_expression(parser);
        return parse_brace_initializer(parser, arr_type, tok.location);
    }

    if (check_token(parser, TOKEN_IDENTIFIER)) {
        /* Labeled block expression: blk: { ... break :blk val; } */
        if (peek_next_token(parser).kind == TOKEN_COLON) {
            Token label_tok = tok;
            advance_token(parser); /* identifier */
            advance_token(parser); /* ':' */
            expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
            expr->kind = EXPR_LABELED_BLOCK;
            expr->location = label_tok.location;
            expr->data.labeled_block.label = label_tok.lexeme;
            expr->data.labeled_block.body = parse_block(parser);
            return expr;
        }

        advance_token(parser);

        if (string_slice_equals_cstr(tok.lexeme, "true") || string_slice_equals_cstr(tok.lexeme, "false")) {
            expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
            expr->kind = EXPR_BOOLEAN_LITERAL;
            expr->location = tok.location;
            expr->data.boolean_literal.value = string_slice_equals_cstr(tok.lexeme, "true");
            return expr;
        }
        if (string_slice_equals_cstr(tok.lexeme, "undefined")) {
            expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
            expr->kind = EXPR_UNDEFINED_LITERAL;
            expr->location = tok.location;
            return expr;
        }
        if (string_slice_equals_cstr(tok.lexeme, "null")) {
            expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
            expr->kind = EXPR_NULL_LITERAL;
            expr->location = tok.location;
            return expr;
        }

        if (check_token(parser, TOKEN_LEFT_BRACE)) {
            TypeExpression *named_type;
            if (string_slice_equals_cstr(tok.lexeme, "void")) {
                diagnostic_report_error(parser->diagnostics, tok.location,
                                        "'void{}' syntax was removed in Zig 0.17");
            }
            named_type = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
            named_type->kind = TYPE_EXPR_NAMED;
            named_type->location = tok.location;
            named_type->data.named.name = tok.lexeme;
            return parse_brace_initializer(parser, named_type, tok.location);
        }

        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_IDENTIFIER;
        expr->location = tok.location;
        expr->data.identifier.name = tok.lexeme;
        return expr;
    }

    if (match_token(parser, TOKEN_LEFT_PAREN)) {
        expr = parse_expression(parser);
        expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after parenthesized expression");
        return expr;
    }

    diagnostic_report_error_with_detail(parser->diagnostics,
                                        tok.location,
                                        "expected expression, found",
                                        token_kind_name(tok.kind));
    if (!check_token(parser, TOKEN_END_OF_FILE)) {
        advance_token(parser);
    }
    expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
    expr->kind = EXPR_INTEGER_LITERAL;
    expr->location = tok.location;
    return expr;
}

static Expression *parse_postfix_expression(Parser *parser) {
    Expression *expr = parse_primary_expression(parser);

    for (;;) {
        SourceLocation loc = parser->current.location;

        if (match_token(parser, TOKEN_LEFT_PAREN)) {
            Expression *call_expr;
            ExpressionListItem *tail = NULL;

            call_expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
            call_expr->kind = EXPR_CALL;
            call_expr->location = loc;
            call_expr->data.call.callee = expr;

            while (!check_token(parser, TOKEN_RIGHT_PAREN) && !check_token(parser, TOKEN_END_OF_FILE)) {
                ExpressionListItem *item;
                item = (ExpressionListItem *)memory_arena_allocate_zeroed(parser->arena, sizeof(ExpressionListItem));
                item->expression = parse_expression(parser);
                if (tail == NULL) {
                    call_expr->data.call.first_arg = item;
                } else {
                    tail->next = item;
                }
                tail = item;
                call_expr->data.call.arg_count += 1U;
                if (!match_token(parser, TOKEN_COMMA)) {
                    break;
                }
            }
            expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after call arguments");
            expr = call_expr;
            continue;
        }

        if (match_token(parser, TOKEN_LEFT_BRACKET)) {
            Expression *first_expr = NULL;
            if (!check_token(parser, TOKEN_PERIOD_PERIOD)) {
                first_expr = parse_expression(parser);
            }
            if (match_token(parser, TOKEN_PERIOD_PERIOD)) {
                Expression *slice_expr;
                Expression *end_expr = NULL;
                if (!check_token(parser, TOKEN_RIGHT_BRACKET)) {
                    end_expr = parse_expression(parser);
                }
                expect_token(parser, TOKEN_RIGHT_BRACKET, "expected ']' after slice expression");
                slice_expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
                slice_expr->kind = EXPR_SLICE;
                slice_expr->location = loc;
                slice_expr->data.slice_expr.base = expr;
                slice_expr->data.slice_expr.start_expr = first_expr;
                slice_expr->data.slice_expr.end_expr = end_expr;
                expr = slice_expr;
            } else {
                Expression *idx_expr;
                expect_token(parser, TOKEN_RIGHT_BRACKET, "expected ']' after index expression");
                idx_expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
                idx_expr->kind = EXPR_INDEX;
                idx_expr->location = loc;
                idx_expr->data.index_access.base = expr;
                idx_expr->data.index_access.index = first_expr;
                expr = idx_expr;
            }
            continue;
        }

        if (match_token(parser, TOKEN_PERIOD_ASTERISK)) {
            Expression *deref_expr;

            deref_expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
            deref_expr->kind = EXPR_DEREFERENCE;
            deref_expr->location = loc;
            deref_expr->data.dereference.operand = expr;
            expr = deref_expr;
            continue;
        }

        if (match_token(parser, TOKEN_PERIOD_QUESTION)) {
            Expression *unwrap_expr;

            unwrap_expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
            unwrap_expr->kind = EXPR_UNWRAP_OPTIONAL;
            unwrap_expr->location = loc;
            unwrap_expr->data.unwrap_optional.operand = expr;
            expr = unwrap_expr;
            continue;
        }

        if (match_token(parser, TOKEN_PERIOD)) {
            Token field_tok = parser->current;
            Expression *field_expr;

            expect_token(parser, TOKEN_IDENTIFIER, "expected field name after '.'");
            /* Qualified struct initializer: mod.Point{ .x = 1 } */
            if (expr->kind == EXPR_IDENTIFIER && check_token(parser, TOKEN_LEFT_BRACE)) {
                TypeExpression *qtype;
                qtype = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
                qtype->kind = TYPE_EXPR_QUALIFIED;
                qtype->location = expr->location;
                qtype->data.qualified.module_name = expr->data.identifier.name;
                qtype->data.qualified.type_name = field_tok.lexeme;
                expr = parse_brace_initializer(parser, qtype, expr->location);
                continue;
            }

            field_expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
            field_expr->kind = EXPR_FIELD_ACCESS;
            field_expr->location = loc;
            field_expr->data.field_access.base = expr;
            field_expr->data.field_access.field_name = field_tok.lexeme;
            expr = field_expr;
            continue;
        }

        break;
    }

    return expr;
}

static Expression *parse_unary_expression(Parser *parser) {
    SourceLocation loc = parser->current.location;
    UnaryOperator op;
    bool_c89 is_unary = BOOL_TRUE;

    if (match_token(parser, TOKEN_KEYWORD_TRY)) {
        Expression *expr;
        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_TRY;
        expr->location = loc;
        expr->data.try_expr.operand = parse_unary_expression(parser);
        return expr;
    }

    if (match_token(parser, TOKEN_MINUS)) {
        op = UNARY_NEGATE;
    } else if (match_token(parser, TOKEN_MINUS_PERCENT)) {
        op = UNARY_NEGATE_WRAP;
    } else if (match_token(parser, TOKEN_BANG)) {
        op = UNARY_LOGICAL_NOT;
    } else if (match_token(parser, TOKEN_TILDE)) {
        op = UNARY_BITWISE_NOT;
    } else if (match_token(parser, TOKEN_AMPERSAND)) {
        op = UNARY_ADDRESS_OF;
    } else {
        is_unary = BOOL_FALSE;
        op = UNARY_NEGATE;
    }

    if (is_unary) {
        Expression *expr;
        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_UNARY;
        expr->location = loc;
        expr->data.unary.op = op;
        expr->data.unary.operand = parse_unary_expression(parser);
        return expr;
    }

    return parse_postfix_expression(parser);
}

static Expression *make_binary_expr(Parser *parser,
                                    BinaryOperator op,
                                    Expression *left,
                                    Expression *right,
                                    SourceLocation loc) {
    Expression *expr;

    expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
    expr->kind = EXPR_BINARY;
    expr->location = loc;
    expr->data.binary.op = op;
    expr->data.binary.left = left;
    expr->data.binary.right = right;
    return expr;
}

static Expression *parse_multiplicative_expression(Parser *parser) {
    Expression *left = parse_unary_expression(parser);

    for (;;) {
        SourceLocation loc = parser->current.location;
        if (match_token(parser, TOKEN_ASTERISK)) {
            left = make_binary_expr(parser, BINARY_MULTIPLY, left, parse_unary_expression(parser), loc);
        } else if (match_token(parser, TOKEN_ASTERISK_PERCENT)) {
            left = make_binary_expr(parser, BINARY_MULTIPLY_WRAP, left, parse_unary_expression(parser), loc);
        } else if (match_token(parser, TOKEN_ASTERISK_PIPE)) {
            left = make_binary_expr(parser, BINARY_MULTIPLY_SAT, left, parse_unary_expression(parser), loc);
        } else if (match_token(parser, TOKEN_SLASH)) {
            left = make_binary_expr(parser, BINARY_DIVIDE, left, parse_unary_expression(parser), loc);
        } else if (match_token(parser, TOKEN_PERCENT)) {
            left = make_binary_expr(parser, BINARY_REMAINDER, left, parse_unary_expression(parser), loc);
        } else if (match_token(parser, TOKEN_ASTERISK_ASTERISK)) {
            diagnostic_report_error(parser->diagnostics, loc,
                                    "array multiplication operator '**' was removed in Zig 0.17; use @splat");
            (void)parse_unary_expression(parser);
        } else {
            break;
        }
    }

    return left;
}

static Expression *parse_additive_expression(Parser *parser) {
    Expression *left = parse_multiplicative_expression(parser);

    for (;;) {
        SourceLocation loc = parser->current.location;
        if (match_token(parser, TOKEN_PLUS)) {
            left = make_binary_expr(parser, BINARY_ADD, left, parse_multiplicative_expression(parser), loc);
        } else if (match_token(parser, TOKEN_PLUS_PERCENT)) {
            left = make_binary_expr(parser, BINARY_ADD_WRAP, left, parse_multiplicative_expression(parser), loc);
        } else if (match_token(parser, TOKEN_PLUS_PIPE)) {
            left = make_binary_expr(parser, BINARY_ADD_SAT, left, parse_multiplicative_expression(parser), loc);
        } else if (match_token(parser, TOKEN_PLUS_PLUS)) {
            left = make_binary_expr(parser, BINARY_CONCAT, left, parse_multiplicative_expression(parser), loc);
        } else if (match_token(parser, TOKEN_MINUS)) {
            left = make_binary_expr(parser, BINARY_SUBTRACT, left, parse_multiplicative_expression(parser), loc);
        } else if (match_token(parser, TOKEN_MINUS_PERCENT)) {
            left = make_binary_expr(parser, BINARY_SUBTRACT_WRAP, left, parse_multiplicative_expression(parser), loc);
        } else if (match_token(parser, TOKEN_MINUS_PIPE)) {
            left = make_binary_expr(parser, BINARY_SUBTRACT_SAT, left, parse_multiplicative_expression(parser), loc);
        } else {
            break;
        }
    }

    return left;
}

static Expression *parse_shift_expression(Parser *parser) {
    Expression *left = parse_additive_expression(parser);

    for (;;) {
        SourceLocation loc = parser->current.location;
        if (match_token(parser, TOKEN_SHIFT_LEFT)) {
            left = make_binary_expr(parser, BINARY_SHIFT_LEFT, left, parse_additive_expression(parser), loc);
        } else if (match_token(parser, TOKEN_SHIFT_LEFT_PIPE)) {
            left = make_binary_expr(parser, BINARY_SHIFT_LEFT_SAT, left, parse_additive_expression(parser), loc);
        } else if (match_token(parser, TOKEN_SHIFT_RIGHT)) {
            left = make_binary_expr(parser, BINARY_SHIFT_RIGHT, left, parse_additive_expression(parser), loc);
        } else {
            break;
        }
    }

    return left;
}

static Expression *parse_bitwise_expression(Parser *parser) {
    Expression *left = parse_shift_expression(parser);

    for (;;) {
        SourceLocation loc = parser->current.location;
        if (match_token(parser, TOKEN_AMPERSAND)) {
            left = make_binary_expr(parser, BINARY_BITWISE_AND, left, parse_shift_expression(parser), loc);
        } else if (match_token(parser, TOKEN_CARET)) {
            left = make_binary_expr(parser, BINARY_BITWISE_XOR, left, parse_shift_expression(parser), loc);
        } else if (match_token(parser, TOKEN_PIPE)) {
            left = make_binary_expr(parser, BINARY_BITWISE_OR, left, parse_shift_expression(parser), loc);
        } else {
            break;
        }
    }

    return left;
}

static Statement *parse_noreturn_fallback_stmt(Parser *parser) {
    SourceLocation loc = parser->current.location;
    Statement *stmt;

    if (match_token(parser, TOKEN_KEYWORD_RETURN)) {
        stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
        stmt->kind = STMT_RETURN;
        stmt->location = loc;
        if (!check_token(parser, TOKEN_SEMICOLON) &&
            !check_token(parser, TOKEN_RIGHT_PAREN) &&
            !check_token(parser, TOKEN_RIGHT_BRACE) &&
            !check_token(parser, TOKEN_COMMA)) {
            stmt->data.return_stmt.value = parse_expression(parser);
        }
        return stmt;
    }
    if (match_token(parser, TOKEN_KEYWORD_BREAK)) {
        stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
        stmt->kind = STMT_BREAK;
        stmt->location = loc;
        if (match_token(parser, TOKEN_COLON)) {
            Token lbl_tok = parser->current;
            expect_token(parser, TOKEN_IDENTIFIER, "expected label after ':' in break");
            stmt->data.break_stmt.target_label = lbl_tok.lexeme;
        }
        if (!check_token(parser, TOKEN_SEMICOLON) &&
            !check_token(parser, TOKEN_RIGHT_PAREN) &&
            !check_token(parser, TOKEN_RIGHT_BRACE) &&
            !check_token(parser, TOKEN_COMMA)) {
            stmt->data.break_stmt.value = parse_expression(parser);
        }
        return stmt;
    }
    if (match_token(parser, TOKEN_KEYWORD_CONTINUE)) {
        stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
        stmt->kind = STMT_CONTINUE;
        stmt->location = loc;
        if (match_token(parser, TOKEN_COLON)) {
            Token lbl_tok = parser->current;
            expect_token(parser, TOKEN_IDENTIFIER, "expected label after ':' in continue");
            stmt->data.continue_stmt.target_label = lbl_tok.lexeme;
        }
        return stmt;
    }
    return NULL;
}

static Expression *parse_orelse_catch_expression(Parser *parser) {
    Expression *left = parse_bitwise_expression(parser);

    for (;;) {
        SourceLocation loc = parser->current.location;
        if (match_token(parser, TOKEN_KEYWORD_ORELSE)) {
            Expression *expr;
            Statement *nr_stmt;
            expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
            expr->kind = EXPR_ORELSE;
            expr->location = loc;
            expr->data.orelse_expr.left = left;
            nr_stmt = parse_noreturn_fallback_stmt(parser);
            if (nr_stmt != NULL) {
                expr->data.orelse_expr.fallback_stmt = nr_stmt;
            } else if (check_token(parser, TOKEN_LEFT_BRACE)) {
                expr->data.orelse_expr.fallback_stmt = parse_block(parser);
            } else {
                expr->data.orelse_expr.right = parse_bitwise_expression(parser);
            }
            left = expr;
        } else if (match_token(parser, TOKEN_KEYWORD_CATCH)) {
            Expression *expr;
            Statement *nr_stmt;
            expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
            expr->kind = EXPR_CATCH;
            expr->location = loc;
            expr->data.catch_expr.left = left;
            if (match_token(parser, TOKEN_PIPE)) {
                Token cap_tok = parser->current;
                expect_token(parser, TOKEN_IDENTIFIER, "expected error capture name");
                expect_token(parser, TOKEN_PIPE, "expected '|' after error capture");
                expr->data.catch_expr.has_capture = BOOL_TRUE;
                expr->data.catch_expr.capture_name = cap_tok.lexeme;
            }
            nr_stmt = parse_noreturn_fallback_stmt(parser);
            if (nr_stmt != NULL) {
                expr->data.catch_expr.fallback_stmt = nr_stmt;
            } else if (check_token(parser, TOKEN_LEFT_BRACE)) {
                expr->data.catch_expr.fallback_stmt = parse_block(parser);
            } else {
                expr->data.catch_expr.fallback_expr = parse_bitwise_expression(parser);
            }
            left = expr;
        } else {
            break;
        }
    }

    return left;
}

static Expression *parse_comparison_expression(Parser *parser) {
    Expression *left = parse_orelse_catch_expression(parser);
    SourceLocation loc = parser->current.location;

    if (match_token(parser, TOKEN_EQUAL_EQUAL)) {
        return make_binary_expr(parser, BINARY_EQUAL, left, parse_orelse_catch_expression(parser), loc);
    }
    if (match_token(parser, TOKEN_BANG_EQUAL)) {
        return make_binary_expr(parser, BINARY_NOT_EQUAL, left, parse_orelse_catch_expression(parser), loc);
    }
    if (match_token(parser, TOKEN_LESS)) {
        return make_binary_expr(parser, BINARY_LESS, left, parse_orelse_catch_expression(parser), loc);
    }
    if (match_token(parser, TOKEN_LESS_EQUAL)) {
        return make_binary_expr(parser, BINARY_LESS_EQUAL, left, parse_orelse_catch_expression(parser), loc);
    }
    if (match_token(parser, TOKEN_GREATER)) {
        return make_binary_expr(parser, BINARY_GREATER, left, parse_orelse_catch_expression(parser), loc);
    }
    if (match_token(parser, TOKEN_GREATER_EQUAL)) {
        return make_binary_expr(parser, BINARY_GREATER_EQUAL, left, parse_orelse_catch_expression(parser), loc);
    }

    return left;
}

static Expression *parse_logical_and_expression(Parser *parser) {
    Expression *left = parse_comparison_expression(parser);

    while (check_token(parser, TOKEN_KEYWORD_AND)) {
        SourceLocation loc = parser->current.location;
        advance_token(parser);
        left = make_binary_expr(parser, BINARY_LOGICAL_AND, left, parse_comparison_expression(parser), loc);
    }

    return left;
}

static Expression *parse_expression(Parser *parser) {
    Expression *left = parse_logical_and_expression(parser);

    while (check_token(parser, TOKEN_KEYWORD_OR)) {
        SourceLocation loc = parser->current.location;
        advance_token(parser);
        left = make_binary_expr(parser, BINARY_LOGICAL_OR, left, parse_logical_and_expression(parser), loc);
    }

    return left;
}

/* --------------------------------------------------------------------------
 * Statement parsing
 * -------------------------------------------------------------------------- */

static bool_c89 token_to_assign_operator(TokenKind kind, AssignmentOperator *out_op) {
    switch (kind) {
        case TOKEN_EQUAL:                *out_op = ASSIGN_SIMPLE;        return BOOL_TRUE;
        case TOKEN_PLUS_EQUAL:           *out_op = ASSIGN_ADD;           return BOOL_TRUE;
        case TOKEN_PLUS_PERCENT_EQUAL:   *out_op = ASSIGN_ADD_WRAP;      return BOOL_TRUE;
        case TOKEN_PLUS_PIPE_EQUAL:      *out_op = ASSIGN_ADD_SAT;       return BOOL_TRUE;
        case TOKEN_MINUS_EQUAL:          *out_op = ASSIGN_SUBTRACT;      return BOOL_TRUE;
        case TOKEN_MINUS_PERCENT_EQUAL:  *out_op = ASSIGN_SUBTRACT_WRAP; return BOOL_TRUE;
        case TOKEN_MINUS_PIPE_EQUAL:     *out_op = ASSIGN_SUBTRACT_SAT;  return BOOL_TRUE;
        case TOKEN_ASTERISK_EQUAL:       *out_op = ASSIGN_MULTIPLY;      return BOOL_TRUE;
        case TOKEN_ASTERISK_PERCENT_EQUAL: *out_op = ASSIGN_MULTIPLY_WRAP; return BOOL_TRUE;
        case TOKEN_ASTERISK_PIPE_EQUAL:  *out_op = ASSIGN_MULTIPLY_SAT;  return BOOL_TRUE;
        case TOKEN_SLASH_EQUAL:          *out_op = ASSIGN_DIVIDE;        return BOOL_TRUE;
        case TOKEN_PERCENT_EQUAL:        *out_op = ASSIGN_REMAINDER;     return BOOL_TRUE;
        case TOKEN_AMPERSAND_EQUAL:      *out_op = ASSIGN_BITWISE_AND;   return BOOL_TRUE;
        case TOKEN_PIPE_EQUAL:           *out_op = ASSIGN_BITWISE_OR;    return BOOL_TRUE;
        case TOKEN_CARET_EQUAL:          *out_op = ASSIGN_BITWISE_XOR;   return BOOL_TRUE;
        case TOKEN_SHIFT_LEFT_EQUAL:     *out_op = ASSIGN_SHIFT_LEFT;    return BOOL_TRUE;
        case TOKEN_SHIFT_LEFT_PIPE_EQUAL: *out_op = ASSIGN_SHIFT_LEFT_SAT; return BOOL_TRUE;
        case TOKEN_SHIFT_RIGHT_EQUAL:    *out_op = ASSIGN_SHIFT_RIGHT;   return BOOL_TRUE;
        default:                         return BOOL_FALSE;
    }
}

static Statement *parse_expression_or_assignment(Parser *parser, bool_c89 require_semicolon) {
    SourceLocation loc = parser->current.location;
    Expression *lhs = parse_expression(parser);
    AssignmentOperator assign_op;
    Statement *stmt;

    if (token_to_assign_operator(parser->current.kind, &assign_op)) {
        advance_token(parser);
        stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
        stmt->kind = STMT_ASSIGNMENT;
        stmt->location = loc;
        stmt->data.assignment.op = assign_op;
        stmt->data.assignment.target = lhs;
        stmt->data.assignment.value = parse_expression(parser);
        if (require_semicolon) {
            expect_token(parser, TOKEN_SEMICOLON, "expected ';' after assignment");
        }
        return stmt;
    }

    stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
    stmt->kind = STMT_EXPRESSION;
    stmt->location = loc;
    stmt->data.expr_stmt.expression = lhs;

    if (require_semicolon && lhs->kind != EXPR_SWITCH && lhs->kind != EXPR_LABELED_BLOCK) {
        expect_token(parser, TOKEN_SEMICOLON, "expected ';' after statement");
    } else if (lhs->kind == EXPR_SWITCH || lhs->kind == EXPR_LABELED_BLOCK) {
        match_token(parser, TOKEN_SEMICOLON);
    }
    return stmt;
}

static Statement *parse_block(Parser *parser) {
    SourceLocation loc = parser->current.location;
    Statement *block;
    Statement *tail = NULL;

    expect_token(parser, TOKEN_LEFT_BRACE, "expected '{' to begin block");
    block = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
    block->kind = STMT_BLOCK;
    block->location = loc;

    while (!check_token(parser, TOKEN_RIGHT_BRACE) && !check_token(parser, TOKEN_END_OF_FILE)) {
        Statement *item = parse_statement(parser);
        if (tail == NULL) {
            block->data.block.first_stmt = item;
        } else {
            tail->next = item;
        }
        tail = item;
    }
    expect_token(parser, TOKEN_RIGHT_BRACE, "expected '}' to close block");
    return block;
}

static Statement *parse_while_statement(Parser *parser, SourceLocation loc, StringSlice label) {
    Statement *stmt;

    stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
    stmt->kind = STMT_WHILE;
    stmt->location = loc;
    stmt->data.while_stmt.label = label;
    expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'while'");
    stmt->data.while_stmt.condition = parse_expression(parser);
    expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after while condition");
    if (match_token(parser, TOKEN_PIPE)) {
        Token cap_tok = parser->current;
        expect_token(parser, TOKEN_IDENTIFIER, "expected optional capture identifier");
        expect_token(parser, TOKEN_PIPE, "expected '|' after optional capture");
        stmt->data.while_stmt.has_capture = BOOL_TRUE;
        stmt->data.while_stmt.capture_name = cap_tok.lexeme;
    }
    if (match_token(parser, TOKEN_COLON)) {
        expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' for while continue expression");
        stmt->data.while_stmt.continue_stmt = parse_expression_or_assignment(parser, BOOL_FALSE);
        expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after while continue expression");
    }
    stmt->data.while_stmt.body = parse_statement(parser);
    return stmt;
}

static Statement *parse_for_statement(Parser *parser, SourceLocation loc, StringSlice label) {
    Statement *stmt;
    Token elem_tok;

    stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
    stmt->kind = STMT_FOR;
    stmt->location = loc;
    stmt->data.for_stmt.label = label;

    expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'for'");
    stmt->data.for_stmt.iterable = parse_expression(parser);
    if (match_token(parser, TOKEN_PERIOD_PERIOD)) {
        stmt->data.for_stmt.is_range = BOOL_TRUE;
        stmt->data.for_stmt.range_end = parse_expression(parser);
    }
    if (match_token(parser, TOKEN_COMMA)) {
        stmt->data.for_stmt.has_index_range = BOOL_TRUE;
        stmt->data.for_stmt.index_start = parse_expression(parser);
        expect_token(parser, TOKEN_PERIOD_PERIOD, "expected '..' in for index range");
    }
    expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after for inputs");

    expect_token(parser, TOKEN_PIPE, "expected '|' for for-loop capture");
    if (match_token(parser, TOKEN_ASTERISK)) {
        stmt->data.for_stmt.elem_is_ptr = BOOL_TRUE;
    }
    elem_tok = parser->current;
    expect_token(parser, TOKEN_IDENTIFIER, "expected capture identifier");
    stmt->data.for_stmt.elem_capture = elem_tok.lexeme;

    if (match_token(parser, TOKEN_COMMA)) {
        Token idx_tok = parser->current;
        expect_token(parser, TOKEN_IDENTIFIER, "expected index capture identifier");
        stmt->data.for_stmt.has_index_capture = BOOL_TRUE;
        stmt->data.for_stmt.index_capture = idx_tok.lexeme;
    }
    expect_token(parser, TOKEN_PIPE, "expected '|' after for-loop capture");

    stmt->data.for_stmt.body = parse_statement(parser);
    return stmt;
}

static Statement *parse_statement(Parser *parser) {
    SourceLocation loc = parser->current.location;
    Statement *stmt;
    StringSlice empty_label;

    empty_label.data = NULL;
    empty_label.length = 0U;

    /* Labeled statement: label: while / label: for / label: { ... } */
    if (check_token(parser, TOKEN_IDENTIFIER) && peek_next_token(parser).kind == TOKEN_COLON) {
        Token label_tok = parser->current;
        advance_token(parser); /* label */
        advance_token(parser); /* ':' */
        if (match_token(parser, TOKEN_KEYWORD_WHILE)) {
            return parse_while_statement(parser, loc, label_tok.lexeme);
        }
        if (match_token(parser, TOKEN_KEYWORD_FOR)) {
            return parse_for_statement(parser, loc, label_tok.lexeme);
        }
        stmt = parse_block(parser);
        stmt->data.block.label = label_tok.lexeme;
        return stmt;
    }

    if (check_token(parser, TOKEN_LEFT_BRACE)) {
        return parse_block(parser);
    }

    if (check_token(parser, TOKEN_KEYWORD_CONST) || check_token(parser, TOKEN_KEYWORD_VAR)) {
        bool_c89 is_const = check_token(parser, TOKEN_KEYWORD_CONST);
        Token name_tok;
        advance_token(parser);

        name_tok = parser->current;
        expect_token(parser, TOKEN_IDENTIFIER, "expected variable name");

        stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
        stmt->kind = STMT_VARIABLE_DECL;
        stmt->location = loc;
        stmt->data.var_decl.is_const = is_const;
        stmt->data.var_decl.name = name_tok.lexeme;

        if (match_token(parser, TOKEN_COLON)) {
            stmt->data.var_decl.type_expr = parse_type_expression(parser);
        }
        if (match_token(parser, TOKEN_KEYWORD_ALIGN)) {
            expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'align'");
            stmt->data.var_decl.align_expr = parse_expression(parser);
            expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after alignment");
        }
        expect_token(parser, TOKEN_EQUAL, "expected '=' in variable declaration");
        stmt->data.var_decl.initializer = parse_expression(parser);
        expect_token(parser, TOKEN_SEMICOLON, "expected ';' after variable declaration");
        return stmt;
    }

    if (match_token(parser, TOKEN_KEYWORD_IF)) {
        stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
        stmt->kind = STMT_IF;
        stmt->location = loc;
        expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'if'");
        stmt->data.if_stmt.condition = parse_expression(parser);
        expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after if condition");
        if (match_token(parser, TOKEN_PIPE)) {
            Token cap_tok = parser->current;
            expect_token(parser, TOKEN_IDENTIFIER, "expected optional capture identifier");
            expect_token(parser, TOKEN_PIPE, "expected '|' after optional capture");
            stmt->data.if_stmt.has_capture = BOOL_TRUE;
            stmt->data.if_stmt.capture_name = cap_tok.lexeme;
        }
        stmt->data.if_stmt.then_branch = parse_statement(parser);
        if (match_token(parser, TOKEN_KEYWORD_ELSE)) {
            stmt->data.if_stmt.else_branch = parse_statement(parser);
        }
        return stmt;
    }

    if (match_token(parser, TOKEN_KEYWORD_WHILE)) {
        return parse_while_statement(parser, loc, empty_label);
    }

    if (match_token(parser, TOKEN_KEYWORD_INLINE)) {
        if (match_token(parser, TOKEN_KEYWORD_FOR)) {
            stmt = parse_for_statement(parser, loc, empty_label);
            stmt->data.for_stmt.is_inline = BOOL_TRUE;
            return stmt;
        }
        if (match_token(parser, TOKEN_KEYWORD_WHILE)) {
            stmt = parse_while_statement(parser, loc, empty_label);
            stmt->data.while_stmt.is_inline = BOOL_TRUE;
            return stmt;
        }
        diagnostic_report_error(parser->diagnostics, parser->current.location,
                                "expected 'for' or 'while' after 'inline'");
    }

    if (match_token(parser, TOKEN_KEYWORD_COMPTIME)) {
        if (check_token(parser, TOKEN_KEYWORD_VAR) || check_token(parser, TOKEN_KEYWORD_CONST)) {
            stmt = parse_statement(parser);
            if (stmt->kind == STMT_VARIABLE_DECL) {
                stmt->data.var_decl.is_comptime = BOOL_TRUE;
            }
            return stmt;
        }
        stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
        stmt->kind = STMT_COMPTIME;
        stmt->location = loc;
        stmt->data.defer_stmt.deferred_stmt = parse_statement(parser);
        return stmt;
    }

    if (match_token(parser, TOKEN_KEYWORD_FOR)) {
        return parse_for_statement(parser, loc, empty_label);
    }

    if (match_token(parser, TOKEN_KEYWORD_RETURN)) {
        stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
        stmt->kind = STMT_RETURN;
        stmt->location = loc;
        if (!check_token(parser, TOKEN_SEMICOLON)) {
            stmt->data.return_stmt.value = parse_expression(parser);
        }
        expect_token(parser, TOKEN_SEMICOLON, "expected ';' after return statement");
        return stmt;
    }

    if (match_token(parser, TOKEN_KEYWORD_BREAK)) {
        stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
        stmt->kind = STMT_BREAK;
        stmt->location = loc;
        if (match_token(parser, TOKEN_COLON)) {
            Token lbl_tok = parser->current;
            expect_token(parser, TOKEN_IDENTIFIER, "expected label after ':' in break");
            stmt->data.break_stmt.target_label = lbl_tok.lexeme;
        }
        if (!check_token(parser, TOKEN_SEMICOLON)) {
            stmt->data.break_stmt.value = parse_expression(parser);
        }
        expect_token(parser, TOKEN_SEMICOLON, "expected ';' after break");
        return stmt;
    }

    if (match_token(parser, TOKEN_KEYWORD_CONTINUE)) {
        stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
        stmt->kind = STMT_CONTINUE;
        stmt->location = loc;
        if (match_token(parser, TOKEN_COLON)) {
            Token lbl_tok = parser->current;
            expect_token(parser, TOKEN_IDENTIFIER, "expected label after ':' in continue");
            stmt->data.continue_stmt.target_label = lbl_tok.lexeme;
        }
        expect_token(parser, TOKEN_SEMICOLON, "expected ';' after continue");
        return stmt;
    }

    if (match_token(parser, TOKEN_KEYWORD_DEFER)) {
        stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
        stmt->kind = STMT_DEFER;
        stmt->location = loc;
        stmt->data.defer_stmt.deferred_stmt = parse_statement(parser);
        return stmt;
    }

    if (match_token(parser, TOKEN_KEYWORD_ERRDEFER)) {
        if (check_token(parser, TOKEN_PIPE)) {
            diagnostic_report_error(parser->diagnostics, parser->current.location,
                                    "'errdefer' payload capture was removed in Zig 0.17");
        }
        stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
        stmt->kind = STMT_ERRDEFER;
        stmt->location = loc;
        stmt->data.defer_stmt.deferred_stmt = parse_statement(parser);
        return stmt;
    }

    return parse_expression_or_assignment(parser, BOOL_TRUE);
}

/* --------------------------------------------------------------------------
 * Top-level declaration parsing
 * -------------------------------------------------------------------------- */

static Declaration *parse_function_declaration(Parser *parser,
                                               bool_c89 is_public,
                                               LinkageKind linkage,
                                               SourceLocation loc) {
    Declaration *decl;
    Token name_tok;
    ParameterDecl *tail = NULL;

    name_tok = parser->current;
    expect_token(parser, TOKEN_IDENTIFIER, "expected function name after 'fn'");

    decl = (Declaration *)memory_arena_allocate_zeroed(parser->arena, sizeof(Declaration));
    decl->kind = DECL_FUNCTION;
    decl->is_public = is_public;
    decl->linkage = linkage;
    decl->name = name_tok.lexeme;
    decl->emitted_name = name_tok.lexeme;
    decl->location = loc;

    expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after function name");
    while (!check_token(parser, TOKEN_RIGHT_PAREN) && !check_token(parser, TOKEN_END_OF_FILE)) {
        ParameterDecl *param;
        bool_c89 is_comptime = BOOL_FALSE;
        Token param_tok;

        if (match_token(parser, TOKEN_KEYWORD_COMPTIME)) {
            is_comptime = BOOL_TRUE;
            decl->data.function.has_comptime_params = BOOL_TRUE;
        }
        (void)match_token(parser, TOKEN_KEYWORD_NOALIAS);
        param_tok = parser->current;
        if (!expect_token(parser, TOKEN_IDENTIFIER, "expected parameter name")) {
            break;
        }
        expect_token(parser, TOKEN_COLON, "expected ':' after parameter name");

        param = (ParameterDecl *)memory_arena_allocate_zeroed(parser->arena, sizeof(ParameterDecl));
        param->is_comptime = is_comptime;
        param->name = param_tok.lexeme;
        param->location = param_tok.location;
        param->type_expr = parse_type_expression(parser);
        if (param->type_expr->kind == TYPE_EXPR_ANYTYPE) {
            param->is_anytype = BOOL_TRUE;
            decl->data.function.has_comptime_params = BOOL_TRUE;
        }

        if (tail == NULL) {
            decl->data.function.first_param = param;
        } else {
            tail->next = param;
        }
        tail = param;
        decl->data.function.param_count += 1U;

        if (!match_token(parser, TOKEN_COMMA)) {
            break;
        }
    }
    expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after parameter list");

    if (match_token(parser, TOKEN_KEYWORD_CALLCONV)) {
        expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'callconv'");
        (void)parse_expression(parser);
        expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after calling convention");
    }
    if (match_token(parser, TOKEN_KEYWORD_LINKSECTION)) {
        expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'linksection'");
        (void)parse_expression(parser);
        expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after linksection");
    }

    decl->data.function.return_type = parse_type_expression(parser);

    if (linkage == LINKAGE_EXTERN && match_token(parser, TOKEN_SEMICOLON)) {
        decl->data.function.body = NULL;
    } else {
        decl->data.function.body = parse_block(parser);
    }

    return decl;
}

static bool_c89 is_qualified_error_merge_start(const Parser *parser) {
    Lexer saved_lexer;
    Token t;

    if (parser->current.kind != TOKEN_IDENTIFIER) {
        return BOOL_FALSE;
    }
    saved_lexer = *parser->lexer;
    t = lexer_next_token(&saved_lexer);
    if (t.kind == TOKEN_PIPE_PIPE) {
        return BOOL_TRUE;
    }
    while (t.kind == TOKEN_PERIOD) {
        t = lexer_next_token(&saved_lexer);
        if (t.kind != TOKEN_IDENTIFIER) {
            return BOOL_FALSE;
        }
        t = lexer_next_token(&saved_lexer);
        if (t.kind == TOKEN_PIPE_PIPE) {
            return BOOL_TRUE;
        }
    }
    return BOOL_FALSE;
}

static bool_c89 is_type_definition_start(const Parser *parser) {
    return check_token(parser, TOKEN_KEYWORD_STRUCT) ||
           check_token(parser, TOKEN_KEYWORD_UNION) ||
           check_token(parser, TOKEN_KEYWORD_ENUM) ||
           check_token(parser, TOKEN_KEYWORD_OPAQUE) ||
           check_token(parser, TOKEN_KEYWORD_ERROR) ||
           (check_token(parser, TOKEN_BUILTIN_IDENTIFIER) &&
            (string_slice_equals_cstr(parser->current.lexeme, "@Type") ||
             string_slice_equals_cstr(parser->current.lexeme, "@Vector"))) ||
           is_qualified_error_merge_start(parser) ||
           (check_token(parser, TOKEN_KEYWORD_EXTERN) &&
            (peek_next_token((Parser *)parser).kind == TOKEN_KEYWORD_STRUCT ||
             peek_next_token((Parser *)parser).kind == TOKEN_KEYWORD_UNION)) ||
           (check_token(parser, TOKEN_KEYWORD_PACKED) &&
            peek_next_token((Parser *)parser).kind == TOKEN_KEYWORD_STRUCT);
}

static Declaration *parse_top_level_declaration(Parser *parser) {
    SourceLocation loc = parser->current.location;
    bool_c89 is_public = BOOL_FALSE;
    LinkageKind linkage = LINKAGE_INTERNAL;

    if (match_token(parser, TOKEN_KEYWORD_PUB)) {
        is_public = BOOL_TRUE;
    }

    (void)match_token(parser, TOKEN_KEYWORD_THREADLOCAL);
    (void)match_token(parser, TOKEN_KEYWORD_NOINLINE);

    if (match_token(parser, TOKEN_KEYWORD_EXPORT)) {
        linkage = LINKAGE_EXPORT;
    } else if (match_token(parser, TOKEN_KEYWORD_EXTERN)) {
        linkage = LINKAGE_EXTERN;
        if (check_token(parser, TOKEN_STRING_LITERAL)) {
            advance_token(parser);
        }
    }

    if (match_token(parser, TOKEN_KEYWORD_TEST)) {
        Declaration *decl;
        const char *test_name = "anonymous";
        size_t test_name_len = 9U;
        if (check_token(parser, TOKEN_STRING_LITERAL)) {
            decode_string_literal(parser, parser->current, &test_name, &test_name_len);
            advance_token(parser);
        }
        decl = (Declaration *)memory_arena_allocate_zeroed(parser->arena, sizeof(Declaration));
        decl->kind = DECL_TEST;
        decl->is_public = BOOL_FALSE;
        decl->linkage = LINKAGE_INTERNAL;
        decl->name.data = test_name;
        decl->name.length = test_name_len;
        decl->location = loc;
        decl->data.function.body = parse_block(parser);
        return decl;
    }

    if (match_token(parser, TOKEN_KEYWORD_FN)) {
        return parse_function_declaration(parser, is_public, linkage, loc);
    }

    if (check_token(parser, TOKEN_KEYWORD_CONST) || check_token(parser, TOKEN_KEYWORD_VAR)) {
        bool_c89 is_const = check_token(parser, TOKEN_KEYWORD_CONST);
        Token name_tok;
        Declaration *decl;

        advance_token(parser);
        name_tok = parser->current;
        expect_token(parser, TOKEN_IDENTIFIER, "expected declaration name");

        if (is_const && match_token(parser, TOKEN_EQUAL)) {
            if (is_type_definition_start(parser)) {
                decl = (Declaration *)memory_arena_allocate_zeroed(parser->arena, sizeof(Declaration));
                decl->kind = DECL_TYPE_ALIAS;
                decl->is_public = is_public;
                decl->linkage = linkage;
                decl->name = name_tok.lexeme;
                decl->emitted_name = name_tok.lexeme;
                decl->location = loc;
                decl->data.type_alias.aliased_type = parse_type_expression(parser);
                expect_token(parser, TOKEN_SEMICOLON, "expected ';' after type declaration");
                return decl;
            }
            decl = (Declaration *)memory_arena_allocate_zeroed(parser->arena, sizeof(Declaration));
            decl->kind = DECL_VARIABLE;
            decl->is_public = is_public;
            decl->linkage = linkage;
            decl->name = name_tok.lexeme;
            decl->emitted_name = name_tok.lexeme;
            decl->location = loc;
            decl->data.variable.is_const = BOOL_TRUE;
            decl->data.variable.initializer = parse_expression(parser);
            expect_token(parser, TOKEN_SEMICOLON, "expected ';' after constant declaration");
            return decl;
        }

        decl = (Declaration *)memory_arena_allocate_zeroed(parser->arena, sizeof(Declaration));
        decl->kind = DECL_VARIABLE;
        decl->is_public = is_public;
        decl->linkage = linkage;
        decl->name = name_tok.lexeme;
        decl->emitted_name = name_tok.lexeme;
        decl->location = loc;
        decl->data.variable.is_const = is_const;

        if (match_token(parser, TOKEN_COLON)) {
            decl->data.variable.type_expr = parse_type_expression(parser);
        }
        if (match_token(parser, TOKEN_KEYWORD_ALIGN)) {
            expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'align'");
            decl->data.variable.align_expr = parse_expression(parser);
            expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after alignment");
        }
        if (match_token(parser, TOKEN_EQUAL)) {
            decl->data.variable.initializer = parse_expression(parser);
        }
        expect_token(parser, TOKEN_SEMICOLON, "expected ';' after variable declaration");
        return decl;
    }

    diagnostic_report_error_with_detail(parser->diagnostics,
                                        parser->current.location,
                                        "expected top-level declaration, found",
                                        token_kind_name(parser->current.kind));
    if (!check_token(parser, TOKEN_END_OF_FILE)) {
        advance_token(parser);
    }
    return NULL;
}

TranslationUnit *parser_parse_translation_unit(Parser *parser,
                                               const char *file_path) {
    TranslationUnit *unit;
    Declaration *tail = NULL;

    unit = (TranslationUnit *)memory_arena_allocate_zeroed(parser->arena, sizeof(TranslationUnit));
    unit->file_path = file_path;

    while (!check_token(parser, TOKEN_END_OF_FILE)) {
        Declaration *decl = parse_top_level_declaration(parser);
        if (decl != NULL) {
            if (tail == NULL) {
                unit->first_decl = decl;
            } else {
                tail->next = decl;
            }
            tail = decl;
            unit->decl_count += 1U;
        }
    }

    return unit;
}
