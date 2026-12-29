#include "parser.h"

#include <string.h>

/* --------------------------------------------------------------------------
 * Forward declarations
 * -------------------------------------------------------------------------- */

static TypeExpression *parse_type_expression(Parser *parser);
static Expression *parse_expression(Parser *parser);
static Statement *parse_statement(Parser *parser);
static Statement *parse_block(Parser *parser);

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
 * Literal decoding helpers
 * -------------------------------------------------------------------------- */

static uint32_t_c89 parse_integer_value(Parser *parser, Token tok) {
    const char *p = tok.lexeme.data;
    const char *end = tok.lexeme.data + tok.lexeme.length;
    uint32_t_c89 base = 10U;
    uint32_t_c89 value = 0U;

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
            return 0U;
        }
        if (digit >= base) {
            diagnostic_report_error_with_slice(parser->diagnostics, tok.location,
                                               "digit out of range for integer literal base",
                                               tok.lexeme);
            return 0U;
        }
        value = value * base + digit;
    }

    return value;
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

static TypeExpression *parse_struct_type(Parser *parser,
                                         bool_c89 is_extern,
                                         bool_c89 is_packed,
                                         SourceLocation loc) {
    TypeExpression *type_expr;
    StructFieldDecl *tail = NULL;

    type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
    type_expr->kind = TYPE_EXPR_STRUCT;
    type_expr->location = loc;
    type_expr->data.struct_type.is_extern = is_extern;
    type_expr->data.struct_type.is_packed = is_packed;

    expect_token(parser, TOKEN_LEFT_BRACE, "expected '{' to begin struct definition");
    while (!check_token(parser, TOKEN_RIGHT_BRACE) && !check_token(parser, TOKEN_END_OF_FILE)) {
        StructFieldDecl *field;
        Token name_tok = parser->current;

        if (!expect_token(parser, TOKEN_IDENTIFIER, "expected struct field name")) {
            break;
        }
        expect_token(parser, TOKEN_COLON, "expected ':' after struct field name");

        field = (StructFieldDecl *)memory_arena_allocate_zeroed(parser->arena, sizeof(StructFieldDecl));
        field->name = name_tok.lexeme;
        field->location = name_tok.location;
        field->type_expr = parse_type_expression(parser);

        if (tail == NULL) {
            type_expr->data.struct_type.first_field = field;
        } else {
            tail->next = field;
        }
        tail = field;
        type_expr->data.struct_type.field_count += 1U;

        if (!match_token(parser, TOKEN_COMMA)) {
            break;
        }
    }
    expect_token(parser, TOKEN_RIGHT_BRACE, "expected '}' to close struct definition");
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

static TypeExpression *parse_type_expression(Parser *parser) {
    SourceLocation loc = parser->current.location;
    TypeExpression *type_expr;

    /* Single-item pointer: *T or *const T */
    if (match_token(parser, TOKEN_ASTERISK)) {
        type_expr = (TypeExpression *)memory_arena_allocate_zeroed(parser->arena, sizeof(TypeExpression));
        type_expr->kind = TYPE_EXPR_POINTER;
        type_expr->location = loc;
        type_expr->data.pointer.pointer_kind = POINTER_SINGLE;
        if (match_token(parser, TOKEN_KEYWORD_CONST)) {
            type_expr->data.pointer.is_const = BOOL_TRUE;
        }
        type_expr->data.pointer.element_type = parse_type_expression(parser);
        return type_expr;
    }

    /* Slice, many-pointer, C-pointer, or array: [...]T */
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

        if (match_token(parser, TOKEN_ASTERISK)) {
            PointerKind pkind = POINTER_MANY;
            bool_c89 has_zero_sentinel = BOOL_FALSE;

            if (check_token(parser, TOKEN_IDENTIFIER) &&
                string_slice_equals_cstr(parser->current.lexeme, "c")) {
                pkind = POINTER_C;
                advance_token(parser);
            } else if (match_token(parser, TOKEN_COLON)) {
                /* [*:0]T */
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
            if (match_token(parser, TOKEN_KEYWORD_CONST)) {
                type_expr->data.pointer.is_const = BOOL_TRUE;
            }
            type_expr->data.pointer.element_type = parse_type_expression(parser);
            return type_expr;
        }

        /* Fixed-size array: [N]T or [N:0]T */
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

    /* extern struct / packed struct / struct */
    if (match_token(parser, TOKEN_KEYWORD_EXTERN)) {
        if (match_token(parser, TOKEN_KEYWORD_STRUCT)) {
            return parse_struct_type(parser, BOOL_TRUE, BOOL_FALSE, loc);
        }
        diagnostic_report_error(parser->diagnostics, parser->current.location,
                                "expected 'struct' after 'extern' in type expression");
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

    if (match_token(parser, TOKEN_KEYWORD_ENUM)) {
        return parse_enum_type(parser, loc);
    }

    /* Named type */
    if (check_token(parser, TOKEN_IDENTIFIER)) {
        Token tok = parser->current;
        advance_token(parser);

        /* Enforce Zig 0.17.1 removal of i0 */
        if (string_slice_equals_cstr(tok.lexeme, "i0")) {
            diagnostic_report_error(parser->diagnostics, tok.location,
                                    "type 'i0' was removed in Zig 0.17");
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

/* --------------------------------------------------------------------------
 * Expression parsing (recursive descent by precedence)
 * -------------------------------------------------------------------------- */

static Expression *parse_brace_initializer(Parser *parser,
                                           TypeExpression *type_expr,
                                           SourceLocation loc) {
    Expression *expr;

    expect_token(parser, TOKEN_LEFT_BRACE, "expected '{' for initializer");

    /* Check if named field initializer: { .field = value, ... } */
    if (check_token(parser, TOKEN_PERIOD) && peek_next_token(parser).kind == TOKEN_IDENTIFIER) {
        FieldInitializer *tail = NULL;
        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_STRUCT_INITIALIZER;
        expr->location = loc;
        expr->data.struct_init.type_expr = type_expr;

        while (!check_token(parser, TOKEN_RIGHT_BRACE) && !check_token(parser, TOKEN_END_OF_FILE)) {
            FieldInitializer *field;
            Token name_tok;

            expect_token(parser, TOKEN_PERIOD, "expected '.' before field name in struct initializer");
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
        expect_token(parser, TOKEN_RIGHT_BRACE, "expected '}' to close struct initializer");
        return expr;
    }

    /* Positional / array initializer: { elem0, elem1, ... } */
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
           string_slice_equals_cstr(name, "@alignOf") ||
           string_slice_equals_cstr(name, "@fromBackingInt");
}

static Expression *parse_primary_expression(Parser *parser) {
    Token tok = parser->current;
    Expression *expr;

    if (check_token(parser, TOKEN_INTEGER_LITERAL)) {
        advance_token(parser);
        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_INTEGER_LITERAL;
        expr->location = tok.location;
        expr->data.integer_literal.value = parse_integer_value(parser, tok);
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

    if (check_token(parser, TOKEN_KEYWORD_IF)) {
        advance_token(parser);
        expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
        expr->kind = EXPR_IF;
        expr->location = tok.location;
        expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'if'");
        expr->data.if_expr.condition = parse_expression(parser);
        expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after if condition");
        expr->data.if_expr.then_expr = parse_expression(parser);
        expect_token(parser, TOKEN_KEYWORD_ELSE, "expected 'else' in if expression");
        expr->data.if_expr.else_expr = parse_expression(parser);
        return expr;
    }

    if (check_token(parser, TOKEN_BUILTIN_IDENTIFIER)) {
        ExpressionListItem *tail = NULL;
        advance_token(parser);

        /* Zig 0.17.1 diagnostics for removed builtins */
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

    /* Array literal with explicit type: [N]T{ ... } */
    if (check_token(parser, TOKEN_LEFT_BRACKET)) {
        TypeExpression *arr_type = parse_type_expression(parser);
        return parse_brace_initializer(parser, arr_type, tok.location);
    }

    if (check_token(parser, TOKEN_IDENTIFIER)) {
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

        /* Struct initializer: TypeName{ ... } */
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
            Expression *idx_expr;

            idx_expr = (Expression *)memory_arena_allocate_zeroed(parser->arena, sizeof(Expression));
            idx_expr->kind = EXPR_INDEX;
            idx_expr->location = loc;
            idx_expr->data.index_access.base = expr;
            idx_expr->data.index_access.index = parse_expression(parser);
            expect_token(parser, TOKEN_RIGHT_BRACKET, "expected ']' after index expression");
            expr = idx_expr;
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

        if (match_token(parser, TOKEN_PERIOD)) {
            Token field_tok = parser->current;
            Expression *field_expr;

            expect_token(parser, TOKEN_IDENTIFIER, "expected field name after '.'");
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
        } else if (match_token(parser, TOKEN_MINUS)) {
            left = make_binary_expr(parser, BINARY_SUBTRACT, left, parse_multiplicative_expression(parser), loc);
        } else if (match_token(parser, TOKEN_MINUS_PERCENT)) {
            left = make_binary_expr(parser, BINARY_SUBTRACT_WRAP, left, parse_multiplicative_expression(parser), loc);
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

static Expression *parse_comparison_expression(Parser *parser) {
    Expression *left = parse_bitwise_expression(parser);
    SourceLocation loc = parser->current.location;

    if (match_token(parser, TOKEN_EQUAL_EQUAL)) {
        return make_binary_expr(parser, BINARY_EQUAL, left, parse_bitwise_expression(parser), loc);
    }
    if (match_token(parser, TOKEN_BANG_EQUAL)) {
        return make_binary_expr(parser, BINARY_NOT_EQUAL, left, parse_bitwise_expression(parser), loc);
    }
    if (match_token(parser, TOKEN_LESS)) {
        return make_binary_expr(parser, BINARY_LESS, left, parse_bitwise_expression(parser), loc);
    }
    if (match_token(parser, TOKEN_LESS_EQUAL)) {
        return make_binary_expr(parser, BINARY_LESS_EQUAL, left, parse_bitwise_expression(parser), loc);
    }
    if (match_token(parser, TOKEN_GREATER)) {
        return make_binary_expr(parser, BINARY_GREATER, left, parse_bitwise_expression(parser), loc);
    }
    if (match_token(parser, TOKEN_GREATER_EQUAL)) {
        return make_binary_expr(parser, BINARY_GREATER_EQUAL, left, parse_bitwise_expression(parser), loc);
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
        case TOKEN_MINUS_EQUAL:          *out_op = ASSIGN_SUBTRACT;      return BOOL_TRUE;
        case TOKEN_MINUS_PERCENT_EQUAL:  *out_op = ASSIGN_SUBTRACT_WRAP; return BOOL_TRUE;
        case TOKEN_ASTERISK_EQUAL:       *out_op = ASSIGN_MULTIPLY;      return BOOL_TRUE;
        case TOKEN_ASTERISK_PERCENT_EQUAL: *out_op = ASSIGN_MULTIPLY_WRAP; return BOOL_TRUE;
        case TOKEN_SLASH_EQUAL:          *out_op = ASSIGN_DIVIDE;        return BOOL_TRUE;
        case TOKEN_PERCENT_EQUAL:        *out_op = ASSIGN_REMAINDER;     return BOOL_TRUE;
        case TOKEN_AMPERSAND_EQUAL:      *out_op = ASSIGN_BITWISE_AND;   return BOOL_TRUE;
        case TOKEN_PIPE_EQUAL:           *out_op = ASSIGN_BITWISE_OR;    return BOOL_TRUE;
        case TOKEN_CARET_EQUAL:          *out_op = ASSIGN_BITWISE_XOR;   return BOOL_TRUE;
        case TOKEN_SHIFT_LEFT_EQUAL:     *out_op = ASSIGN_SHIFT_LEFT;    return BOOL_TRUE;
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
    } else {
        stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
        stmt->kind = STMT_EXPRESSION;
        stmt->location = loc;
        stmt->data.expr_stmt.expression = lhs;
    }

    if (require_semicolon) {
        expect_token(parser, TOKEN_SEMICOLON, "expected ';' after statement");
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

static Statement *parse_statement(Parser *parser) {
    SourceLocation loc = parser->current.location;
    Statement *stmt;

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
        stmt->data.if_stmt.then_branch = parse_statement(parser);
        if (match_token(parser, TOKEN_KEYWORD_ELSE)) {
            stmt->data.if_stmt.else_branch = parse_statement(parser);
        }
        return stmt;
    }

    if (match_token(parser, TOKEN_KEYWORD_WHILE)) {
        stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
        stmt->kind = STMT_WHILE;
        stmt->location = loc;
        expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'while'");
        stmt->data.while_stmt.condition = parse_expression(parser);
        expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after while condition");
        if (match_token(parser, TOKEN_COLON)) {
            expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' for while continue expression");
            stmt->data.while_stmt.continue_stmt = parse_expression_or_assignment(parser, BOOL_FALSE);
            expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after while continue expression");
        }
        stmt->data.while_stmt.body = parse_statement(parser);
        return stmt;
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
        expect_token(parser, TOKEN_SEMICOLON, "expected ';' after break");
        return stmt;
    }

    if (match_token(parser, TOKEN_KEYWORD_CONTINUE)) {
        stmt = (Statement *)memory_arena_allocate_zeroed(parser->arena, sizeof(Statement));
        stmt->kind = STMT_CONTINUE;
        stmt->location = loc;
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
        stmt->kind = STMT_DEFER;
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
    decl->location = loc;

    expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after function name");
    while (!check_token(parser, TOKEN_RIGHT_PAREN) && !check_token(parser, TOKEN_END_OF_FILE)) {
        ParameterDecl *param;
        Token param_tok = parser->current;

        if (!expect_token(parser, TOKEN_IDENTIFIER, "expected parameter name")) {
            break;
        }
        expect_token(parser, TOKEN_COLON, "expected ':' after parameter name");

        param = (ParameterDecl *)memory_arena_allocate_zeroed(parser->arena, sizeof(ParameterDecl));
        param->name = param_tok.lexeme;
        param->location = param_tok.location;
        param->type_expr = parse_type_expression(parser);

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

    /* Optional callconv(.c) */
    if (match_token(parser, TOKEN_KEYWORD_CALLCONV)) {
        expect_token(parser, TOKEN_LEFT_PAREN, "expected '(' after 'callconv'");
        (void)parse_expression(parser);
        expect_token(parser, TOKEN_RIGHT_PAREN, "expected ')' after calling convention");
    }

    decl->data.function.return_type = parse_type_expression(parser);

    if (linkage == LINKAGE_EXTERN && match_token(parser, TOKEN_SEMICOLON)) {
        decl->data.function.body = NULL;
    } else {
        decl->data.function.body = parse_block(parser);
    }

    return decl;
}

static bool_c89 is_type_definition_start(const Parser *parser) {
    return check_token(parser, TOKEN_KEYWORD_STRUCT) ||
           check_token(parser, TOKEN_KEYWORD_ENUM) ||
           (check_token(parser, TOKEN_KEYWORD_EXTERN) &&
            peek_next_token((Parser *)parser).kind == TOKEN_KEYWORD_STRUCT) ||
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

    if (match_token(parser, TOKEN_KEYWORD_EXPORT)) {
        linkage = LINKAGE_EXPORT;
    } else if (match_token(parser, TOKEN_KEYWORD_EXTERN)) {
        linkage = LINKAGE_EXTERN;
        if (check_token(parser, TOKEN_STRING_LITERAL)) {
            /* Optional ABI string literal such as extern "c" */
            advance_token(parser);
        }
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

        /* Check for type alias / struct / enum definition: const Point = struct { ... }; */
        if (is_const && match_token(parser, TOKEN_EQUAL)) {
            if (is_type_definition_start(parser)) {
                decl = (Declaration *)memory_arena_allocate_zeroed(parser->arena, sizeof(Declaration));
                decl->kind = DECL_TYPE_ALIAS;
                decl->is_public = is_public;
                decl->linkage = linkage;
                decl->name = name_tok.lexeme;
                decl->location = loc;
                decl->data.type_alias.aliased_type = parse_type_expression(parser);
                expect_token(parser, TOKEN_SEMICOLON, "expected ';' after type declaration");
                return decl;
            }
            /* Untyped top-level constant */
            decl = (Declaration *)memory_arena_allocate_zeroed(parser->arena, sizeof(Declaration));
            decl->kind = DECL_VARIABLE;
            decl->is_public = is_public;
            decl->linkage = linkage;
            decl->name = name_tok.lexeme;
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
        decl->location = loc;
        decl->data.variable.is_const = is_const;

        if (match_token(parser, TOKEN_COLON)) {
            decl->data.variable.type_expr = parse_type_expression(parser);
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
