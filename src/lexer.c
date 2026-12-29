#include "lexer.h"

#include <string.h>

typedef struct KeywordEntry {
    const char *text;
    TokenKind kind;
} KeywordEntry;

static const KeywordEntry KEYWORD_TABLE[] = {
    { "align",       TOKEN_KEYWORD_ALIGN },
    { "allowzero",   TOKEN_KEYWORD_ALLOWZERO },
    { "and",         TOKEN_KEYWORD_AND },
    { "anytype",     TOKEN_KEYWORD_ANYTYPE },
    { "asm",         TOKEN_KEYWORD_ASM },
    { "break",       TOKEN_KEYWORD_BREAK },
    { "callconv",    TOKEN_KEYWORD_CALLCONV },
    { "catch",       TOKEN_KEYWORD_CATCH },
    { "comptime",    TOKEN_KEYWORD_COMPTIME },
    { "const",       TOKEN_KEYWORD_CONST },
    { "continue",    TOKEN_KEYWORD_CONTINUE },
    { "defer",       TOKEN_KEYWORD_DEFER },
    { "else",        TOKEN_KEYWORD_ELSE },
    { "enum",        TOKEN_KEYWORD_ENUM },
    { "errdefer",    TOKEN_KEYWORD_ERRDEFER },
    { "error",       TOKEN_KEYWORD_ERROR },
    { "export",      TOKEN_KEYWORD_EXPORT },
    { "extern",      TOKEN_KEYWORD_EXTERN },
    { "fn",          TOKEN_KEYWORD_FN },
    { "for",         TOKEN_KEYWORD_FOR },
    { "if",          TOKEN_KEYWORD_IF },
    { "inline",      TOKEN_KEYWORD_INLINE },
    { "linksection", TOKEN_KEYWORD_LINKSECTION },
    { "noalias",     TOKEN_KEYWORD_NOALIAS },
    { "noinline",    TOKEN_KEYWORD_NOINLINE },
    { "opaque",      TOKEN_KEYWORD_OPAQUE },
    { "or",          TOKEN_KEYWORD_OR },
    { "orelse",      TOKEN_KEYWORD_ORELSE },
    { "packed",      TOKEN_KEYWORD_PACKED },
    { "pub",         TOKEN_KEYWORD_PUB },
    { "return",      TOKEN_KEYWORD_RETURN },
    { "struct",      TOKEN_KEYWORD_STRUCT },
    { "switch",      TOKEN_KEYWORD_SWITCH },
    { "test",        TOKEN_KEYWORD_TEST },
    { "threadlocal", TOKEN_KEYWORD_THREADLOCAL },
    { "try",         TOKEN_KEYWORD_TRY },
    { "union",       TOKEN_KEYWORD_UNION },
    { "unreachable", TOKEN_KEYWORD_UNREACHABLE },
    { "var",         TOKEN_KEYWORD_VAR },
    { "volatile",    TOKEN_KEYWORD_VOLATILE },
    { "while",       TOKEN_KEYWORD_WHILE },
    { NULL,          TOKEN_INVALID }
};

const char *token_kind_name(TokenKind kind) {
    switch (kind) {
        case TOKEN_END_OF_FILE: return "end of file";
        case TOKEN_INVALID: return "invalid token";
        case TOKEN_IDENTIFIER: return "identifier";
        case TOKEN_BUILTIN_IDENTIFIER: return "builtin identifier";
        case TOKEN_INTEGER_LITERAL: return "integer literal";
        case TOKEN_FLOAT_LITERAL: return "float literal";
        case TOKEN_CHARACTER_LITERAL: return "character literal";
        case TOKEN_STRING_LITERAL: return "string literal";
        case TOKEN_MULTILINE_STRING_LINE: return "multiline string line";
        case TOKEN_KEYWORD_ALIGN: return "align";
        case TOKEN_KEYWORD_ALLOWZERO: return "allowzero";
        case TOKEN_KEYWORD_AND: return "and";
        case TOKEN_KEYWORD_ANYTYPE: return "anytype";
        case TOKEN_KEYWORD_ASM: return "asm";
        case TOKEN_KEYWORD_BREAK: return "break";
        case TOKEN_KEYWORD_CALLCONV: return "callconv";
        case TOKEN_KEYWORD_CATCH: return "catch";
        case TOKEN_KEYWORD_COMPTIME: return "comptime";
        case TOKEN_KEYWORD_CONST: return "const";
        case TOKEN_KEYWORD_CONTINUE: return "continue";
        case TOKEN_KEYWORD_DEFER: return "defer";
        case TOKEN_KEYWORD_ELSE: return "else";
        case TOKEN_KEYWORD_ENUM: return "enum";
        case TOKEN_KEYWORD_ERRDEFER: return "errdefer";
        case TOKEN_KEYWORD_ERROR: return "error";
        case TOKEN_KEYWORD_EXPORT: return "export";
        case TOKEN_KEYWORD_EXTERN: return "extern";
        case TOKEN_KEYWORD_FN: return "fn";
        case TOKEN_KEYWORD_FOR: return "for";
        case TOKEN_KEYWORD_IF: return "if";
        case TOKEN_KEYWORD_INLINE: return "inline";
        case TOKEN_KEYWORD_LINKSECTION: return "linksection";
        case TOKEN_KEYWORD_NOALIAS: return "noalias";
        case TOKEN_KEYWORD_NOINLINE: return "noinline";
        case TOKEN_KEYWORD_OPAQUE: return "opaque";
        case TOKEN_KEYWORD_OR: return "or";
        case TOKEN_KEYWORD_ORELSE: return "orelse";
        case TOKEN_KEYWORD_PACKED: return "packed";
        case TOKEN_KEYWORD_PUB: return "pub";
        case TOKEN_KEYWORD_RETURN: return "return";
        case TOKEN_KEYWORD_STRUCT: return "struct";
        case TOKEN_KEYWORD_SWITCH: return "switch";
        case TOKEN_KEYWORD_TEST: return "test";
        case TOKEN_KEYWORD_THREADLOCAL: return "threadlocal";
        case TOKEN_KEYWORD_TRY: return "try";
        case TOKEN_KEYWORD_UNION: return "union";
        case TOKEN_KEYWORD_UNREACHABLE: return "unreachable";
        case TOKEN_KEYWORD_VAR: return "var";
        case TOKEN_KEYWORD_VOLATILE: return "volatile";
        case TOKEN_KEYWORD_WHILE: return "while";
        case TOKEN_LEFT_PAREN: return "(";
        case TOKEN_RIGHT_PAREN: return ")";
        case TOKEN_LEFT_BRACE: return "{";
        case TOKEN_RIGHT_BRACE: return "}";
        case TOKEN_LEFT_BRACKET: return "[";
        case TOKEN_RIGHT_BRACKET: return "]";
        case TOKEN_SEMICOLON: return ";";
        case TOKEN_COLON: return ":";
        case TOKEN_COMMA: return ",";
        case TOKEN_PERIOD: return ".";
        case TOKEN_PERIOD_PERIOD: return "..";
        case TOKEN_PERIOD_PERIOD_PERIOD: return "...";
        case TOKEN_PERIOD_ASTERISK: return ".*";
        case TOKEN_PERIOD_QUESTION: return ".?";
        case TOKEN_QUESTION: return "?";
        case TOKEN_ARROW: return "->";
        case TOKEN_FAT_ARROW: return "=>";
        case TOKEN_PLUS: return "+";
        case TOKEN_PLUS_PERCENT: return "+%";
        case TOKEN_PLUS_PIPE: return "+|";
        case TOKEN_PLUS_PLUS: return "++";
        case TOKEN_PLUS_EQUAL: return "+=";
        case TOKEN_PLUS_PERCENT_EQUAL: return "+%=";
        case TOKEN_PLUS_PIPE_EQUAL: return "+|=";
        case TOKEN_MINUS: return "-";
        case TOKEN_MINUS_PERCENT: return "-%";
        case TOKEN_MINUS_PIPE: return "-|";
        case TOKEN_MINUS_EQUAL: return "-=";
        case TOKEN_MINUS_PERCENT_EQUAL: return "-%=";
        case TOKEN_MINUS_PIPE_EQUAL: return "-|=";
        case TOKEN_ASTERISK: return "*";
        case TOKEN_ASTERISK_PERCENT: return "*%";
        case TOKEN_ASTERISK_PIPE: return "*|";
        case TOKEN_ASTERISK_ASTERISK: return "**";
        case TOKEN_ASTERISK_EQUAL: return "*=";
        case TOKEN_ASTERISK_PERCENT_EQUAL: return "*%=";
        case TOKEN_ASTERISK_PIPE_EQUAL: return "*|=";
        case TOKEN_SLASH: return "/";
        case TOKEN_SLASH_EQUAL: return "/=";
        case TOKEN_PERCENT: return "%";
        case TOKEN_PERCENT_EQUAL: return "%=";
        case TOKEN_AMPERSAND: return "&";
        case TOKEN_AMPERSAND_EQUAL: return "&=";
        case TOKEN_PIPE: return "|";
        case TOKEN_PIPE_PIPE: return "||";
        case TOKEN_PIPE_EQUAL: return "|=";
        case TOKEN_CARET: return "^";
        case TOKEN_CARET_EQUAL: return "^=";
        case TOKEN_TILDE: return "~";
        case TOKEN_SHIFT_LEFT: return "<<";
        case TOKEN_SHIFT_LEFT_EQUAL: return "<<=";
        case TOKEN_SHIFT_LEFT_PIPE: return "<<|";
        case TOKEN_SHIFT_LEFT_PIPE_EQUAL: return "<<|=";
        case TOKEN_SHIFT_RIGHT: return ">>";
        case TOKEN_SHIFT_RIGHT_EQUAL: return ">>=";
        case TOKEN_EQUAL: return "=";
        case TOKEN_EQUAL_EQUAL: return "==";
        case TOKEN_BANG: return "!";
        case TOKEN_BANG_EQUAL: return "!=";
        case TOKEN_LESS: return "<";
        case TOKEN_LESS_EQUAL: return "<=";
        case TOKEN_GREATER: return ">";
        case TOKEN_GREATER_EQUAL: return ">=";
    }
    return "unknown";
}

static bool_c89 is_ascii_alpha(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

static bool_c89 is_ascii_digit(char ch) {
    return ch >= '0' && ch <= '9';
}

static bool_c89 is_identifier_start(char ch) {
    return is_ascii_alpha(ch) || ch == '_';
}

static bool_c89 is_identifier_continue(char ch) {
    return is_ascii_alpha(ch) || is_ascii_digit(ch) || ch == '_';
}

static bool_c89 is_at_end(const Lexer *lexer) {
    return lexer->cursor >= lexer->source_end;
}

static char peek_char(const Lexer *lexer) {
    if (is_at_end(lexer)) {
        return '\0';
    }
    return *lexer->cursor;
}

static char peek_next_char(const Lexer *lexer) {
    if (lexer->cursor + 1 >= lexer->source_end) {
        return '\0';
    }
    return lexer->cursor[1];
}

static char advance_char(Lexer *lexer) {
    char ch;

    if (is_at_end(lexer)) {
        return '\0';
    }
    ch = *lexer->cursor;
    lexer->cursor += 1;
    if (ch == '\n') {
        lexer->line_number += 1U;
        lexer->column_number = 1U;
    } else {
        lexer->column_number += 1U;
    }
    return ch;
}

static bool_c89 match_char(Lexer *lexer, char expected) {
    if (is_at_end(lexer) || *lexer->cursor != expected) {
        return BOOL_FALSE;
    }
    advance_char(lexer);
    return BOOL_TRUE;
}

static SourceLocation current_location(const Lexer *lexer) {
    SourceLocation loc;

    loc.file_path = lexer->file_path;
    loc.line_number = lexer->line_number;
    loc.column_number = lexer->column_number;
    return loc;
}

static void skip_whitespace_and_comments(Lexer *lexer) {
    for (;;) {
        char ch;

        if (is_at_end(lexer)) {
            return;
        }
        ch = peek_char(lexer);
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            advance_char(lexer);
            continue;
        }
        if (ch == '/' && peek_next_char(lexer) == '/') {
            advance_char(lexer);
            advance_char(lexer);
            while (!is_at_end(lexer) && peek_char(lexer) != '\n') {
                advance_char(lexer);
            }
            continue;
        }
        return;
    }
}

static TokenKind lookup_keyword(const char *data, size_t length) {
    size_t index;

    for (index = 0; KEYWORD_TABLE[index].text != NULL; index += 1U) {
        const char *kw = KEYWORD_TABLE[index].text;
        if (strlen(kw) == length && memcmp(data, kw, length) == 0) {
            return KEYWORD_TABLE[index].kind;
        }
    }
    return TOKEN_IDENTIFIER;
}

static Token make_token(TokenKind kind,
                        const char *start,
                        const char *end,
                        SourceLocation loc) {
    Token tok;

    tok.kind = kind;
    tok.lexeme.data = start;
    tok.lexeme.length = (size_t)(end - start);
    tok.location = loc;
    return tok;
}

void lexer_initialize(Lexer *lexer,
                      const char *file_path,
                      const char *source_data,
                      size_t source_length,
                      DiagnosticContext *diagnostics) {
    lexer->file_path = file_path;
    lexer->source_begin = source_data;
    lexer->source_end = source_data + source_length;
    lexer->cursor = source_data;
    lexer->line_number = 1U;
    lexer->column_number = 1U;
    lexer->diagnostics = diagnostics;
}

static Token lex_number(Lexer *lexer, const char *start, SourceLocation loc) {
    bool_c89 is_float = BOOL_FALSE;

    /* Hex, octal, or binary integer literal */
    if (*start == '0' && !is_at_end(lexer)) {
        char next = peek_char(lexer);
        if (next == 'x' || next == 'X' || next == 'b' || next == 'B' ||
            next == 'o' || next == 'O') {
            advance_char(lexer);
            while (!is_at_end(lexer)) {
                char ch = peek_char(lexer);
                if (is_ascii_digit(ch) || is_ascii_alpha(ch) || ch == '_') {
                    advance_char(lexer);
                } else {
                    break;
                }
            }
            return make_token(TOKEN_INTEGER_LITERAL, start, lexer->cursor, loc);
        }
    }

    while (!is_at_end(lexer)) {
        char ch = peek_char(lexer);
        if (is_ascii_digit(ch) || ch == '_') {
            advance_char(lexer);
        } else if (ch == '.' && peek_next_char(lexer) != '.' && !is_float) {
            is_float = BOOL_TRUE;
            advance_char(lexer);
        } else if ((ch == 'e' || ch == 'E') && is_float) {
            advance_char(lexer);
            if (!is_at_end(lexer) && (peek_char(lexer) == '+' || peek_char(lexer) == '-')) {
                advance_char(lexer);
            }
        } else {
            break;
        }
    }
    return make_token(is_float ? TOKEN_FLOAT_LITERAL : TOKEN_INTEGER_LITERAL,
                      start, lexer->cursor, loc);
}

static Token lex_string(Lexer *lexer, const char *start, SourceLocation loc) {
    while (!is_at_end(lexer)) {
        char ch = advance_char(lexer);
        if (ch == '\\') {
            if (!is_at_end(lexer)) {
                advance_char(lexer);
            }
        } else if (ch == '"') {
            return make_token(TOKEN_STRING_LITERAL, start, lexer->cursor, loc);
        } else if (ch == '\n') {
            diagnostic_report_error(lexer->diagnostics, loc,
                                    "unterminated string literal");
            return make_token(TOKEN_INVALID, start, lexer->cursor, loc);
        }
    }
    diagnostic_report_error(lexer->diagnostics, loc,
                            "unterminated string literal");
    return make_token(TOKEN_INVALID, start, lexer->cursor, loc);
}

static Token lex_character(Lexer *lexer, const char *start, SourceLocation loc) {
    while (!is_at_end(lexer)) {
        char ch = advance_char(lexer);
        if (ch == '\\') {
            if (!is_at_end(lexer)) {
                advance_char(lexer);
            }
        } else if (ch == '\'') {
            return make_token(TOKEN_CHARACTER_LITERAL, start, lexer->cursor, loc);
        } else if (ch == '\n') {
            diagnostic_report_error(lexer->diagnostics, loc,
                                    "unterminated character literal");
            return make_token(TOKEN_INVALID, start, lexer->cursor, loc);
        }
    }
    diagnostic_report_error(lexer->diagnostics, loc,
                            "unterminated character literal");
    return make_token(TOKEN_INVALID, start, lexer->cursor, loc);
}

Token lexer_next_token(Lexer *lexer) {
    SourceLocation loc;
    const char *start;
    char ch;

    skip_whitespace_and_comments(lexer);
    loc = current_location(lexer);
    start = lexer->cursor;

    if (is_at_end(lexer)) {
        return make_token(TOKEN_END_OF_FILE, start, start, loc);
    }

    ch = advance_char(lexer);

    if (is_identifier_start(ch)) {
        TokenKind kind;
        while (!is_at_end(lexer) && is_identifier_continue(peek_char(lexer))) {
            advance_char(lexer);
        }
        kind = lookup_keyword(start, (size_t)(lexer->cursor - start));
        return make_token(kind, start, lexer->cursor, loc);
    }

    if (is_ascii_digit(ch)) {
        return lex_number(lexer, start, loc);
    }

    if (ch == '@') {
        /* Escaped identifier: @"struct", @"enum", @"union", etc. */
        if (peek_char(lexer) == '"') {
            const char *ident_start;
            advance_char(lexer); /* '"' */
            ident_start = lexer->cursor;
            while (!is_at_end(lexer) && peek_char(lexer) != '"' && peek_char(lexer) != '\n') {
                advance_char(lexer);
            }
            {
                const char *ident_end = lexer->cursor;
                if (peek_char(lexer) == '"') {
                    advance_char(lexer);
                }
                return make_token(TOKEN_IDENTIFIER, ident_start, ident_end, loc);
            }
        }
        if (is_identifier_start(peek_char(lexer))) {
            while (!is_at_end(lexer) && is_identifier_continue(peek_char(lexer))) {
                advance_char(lexer);
            }
            return make_token(TOKEN_BUILTIN_IDENTIFIER, start, lexer->cursor, loc);
        }
        diagnostic_report_error(lexer->diagnostics, loc,
                                "expected builtin identifier after '@'");
        return make_token(TOKEN_INVALID, start, lexer->cursor, loc);
    }

    if (ch == '"') {
        return lex_string(lexer, start, loc);
    }

    if (ch == '\'') {
        return lex_character(lexer, start, loc);
    }

    if (ch == '\\' && peek_char(lexer) == '\\') {
        advance_char(lexer);
        while (!is_at_end(lexer) && peek_char(lexer) != '\n' && peek_char(lexer) != '\r') {
            advance_char(lexer);
        }
        return make_token(TOKEN_MULTILINE_STRING_LINE, start, lexer->cursor, loc);
    }

    switch (ch) {
        case '(': return make_token(TOKEN_LEFT_PAREN, start, lexer->cursor, loc);
        case ')': return make_token(TOKEN_RIGHT_PAREN, start, lexer->cursor, loc);
        case '{': return make_token(TOKEN_LEFT_BRACE, start, lexer->cursor, loc);
        case '}': return make_token(TOKEN_RIGHT_BRACE, start, lexer->cursor, loc);
        case '[': return make_token(TOKEN_LEFT_BRACKET, start, lexer->cursor, loc);
        case ']': return make_token(TOKEN_RIGHT_BRACKET, start, lexer->cursor, loc);
        case ';': return make_token(TOKEN_SEMICOLON, start, lexer->cursor, loc);
        case ':': return make_token(TOKEN_COLON, start, lexer->cursor, loc);
        case ',': return make_token(TOKEN_COMMA, start, lexer->cursor, loc);
        case '?': return make_token(TOKEN_QUESTION, start, lexer->cursor, loc);
        case '~': return make_token(TOKEN_TILDE, start, lexer->cursor, loc);

        case '.':
            if (match_char(lexer, '.')) {
                if (match_char(lexer, '.')) {
                    return make_token(TOKEN_PERIOD_PERIOD_PERIOD, start, lexer->cursor, loc);
                }
                return make_token(TOKEN_PERIOD_PERIOD, start, lexer->cursor, loc);
            }
            if (match_char(lexer, '*')) {
                return make_token(TOKEN_PERIOD_ASTERISK, start, lexer->cursor, loc);
            }
            if (match_char(lexer, '?')) {
                return make_token(TOKEN_PERIOD_QUESTION, start, lexer->cursor, loc);
            }
            return make_token(TOKEN_PERIOD, start, lexer->cursor, loc);

        case '+':
            if (match_char(lexer, '+')) {
                return make_token(TOKEN_PLUS_PLUS, start, lexer->cursor, loc);
            }
            if (match_char(lexer, '%')) {
                if (match_char(lexer, '=')) {
                    return make_token(TOKEN_PLUS_PERCENT_EQUAL, start, lexer->cursor, loc);
                }
                return make_token(TOKEN_PLUS_PERCENT, start, lexer->cursor, loc);
            }
            if (match_char(lexer, '|')) {
                if (match_char(lexer, '=')) {
                    return make_token(TOKEN_PLUS_PIPE_EQUAL, start, lexer->cursor, loc);
                }
                return make_token(TOKEN_PLUS_PIPE, start, lexer->cursor, loc);
            }
            if (match_char(lexer, '=')) {
                return make_token(TOKEN_PLUS_EQUAL, start, lexer->cursor, loc);
            }
            return make_token(TOKEN_PLUS, start, lexer->cursor, loc);

        case '-':
            if (match_char(lexer, '>')) {
                return make_token(TOKEN_ARROW, start, lexer->cursor, loc);
            }
            if (match_char(lexer, '%')) {
                if (match_char(lexer, '=')) {
                    return make_token(TOKEN_MINUS_PERCENT_EQUAL, start, lexer->cursor, loc);
                }
                return make_token(TOKEN_MINUS_PERCENT, start, lexer->cursor, loc);
            }
            if (match_char(lexer, '|')) {
                if (match_char(lexer, '=')) {
                    return make_token(TOKEN_MINUS_PIPE_EQUAL, start, lexer->cursor, loc);
                }
                return make_token(TOKEN_MINUS_PIPE, start, lexer->cursor, loc);
            }
            if (match_char(lexer, '=')) {
                return make_token(TOKEN_MINUS_EQUAL, start, lexer->cursor, loc);
            }
            return make_token(TOKEN_MINUS, start, lexer->cursor, loc);

        case '*':
            if (match_char(lexer, '*')) {
                return make_token(TOKEN_ASTERISK_ASTERISK, start, lexer->cursor, loc);
            }
            if (match_char(lexer, '%')) {
                if (match_char(lexer, '=')) {
                    return make_token(TOKEN_ASTERISK_PERCENT_EQUAL, start, lexer->cursor, loc);
                }
                return make_token(TOKEN_ASTERISK_PERCENT, start, lexer->cursor, loc);
            }
            if (match_char(lexer, '|')) {
                if (match_char(lexer, '=')) {
                    return make_token(TOKEN_ASTERISK_PIPE_EQUAL, start, lexer->cursor, loc);
                }
                return make_token(TOKEN_ASTERISK_PIPE, start, lexer->cursor, loc);
            }
            if (match_char(lexer, '=')) {
                return make_token(TOKEN_ASTERISK_EQUAL, start, lexer->cursor, loc);
            }
            return make_token(TOKEN_ASTERISK, start, lexer->cursor, loc);

        case '/':
            if (match_char(lexer, '=')) {
                return make_token(TOKEN_SLASH_EQUAL, start, lexer->cursor, loc);
            }
            return make_token(TOKEN_SLASH, start, lexer->cursor, loc);

        case '%':
            if (match_char(lexer, '=')) {
                return make_token(TOKEN_PERCENT_EQUAL, start, lexer->cursor, loc);
            }
            return make_token(TOKEN_PERCENT, start, lexer->cursor, loc);

        case '&':
            if (match_char(lexer, '=')) {
                return make_token(TOKEN_AMPERSAND_EQUAL, start, lexer->cursor, loc);
            }
            return make_token(TOKEN_AMPERSAND, start, lexer->cursor, loc);

        case '|':
            if (match_char(lexer, '|')) {
                return make_token(TOKEN_PIPE_PIPE, start, lexer->cursor, loc);
            }
            if (match_char(lexer, '=')) {
                return make_token(TOKEN_PIPE_EQUAL, start, lexer->cursor, loc);
            }
            return make_token(TOKEN_PIPE, start, lexer->cursor, loc);

        case '^':
            if (match_char(lexer, '=')) {
                return make_token(TOKEN_CARET_EQUAL, start, lexer->cursor, loc);
            }
            return make_token(TOKEN_CARET, start, lexer->cursor, loc);

        case '=':
            if (match_char(lexer, '=')) {
                return make_token(TOKEN_EQUAL_EQUAL, start, lexer->cursor, loc);
            }
            if (match_char(lexer, '>')) {
                return make_token(TOKEN_FAT_ARROW, start, lexer->cursor, loc);
            }
            return make_token(TOKEN_EQUAL, start, lexer->cursor, loc);

        case '!':
            if (match_char(lexer, '=')) {
                return make_token(TOKEN_BANG_EQUAL, start, lexer->cursor, loc);
            }
            return make_token(TOKEN_BANG, start, lexer->cursor, loc);

        case '<':
            if (match_char(lexer, '<')) {
                if (match_char(lexer, '|')) {
                    if (match_char(lexer, '=')) {
                        return make_token(TOKEN_SHIFT_LEFT_PIPE_EQUAL, start, lexer->cursor, loc);
                    }
                    return make_token(TOKEN_SHIFT_LEFT_PIPE, start, lexer->cursor, loc);
                }
                if (match_char(lexer, '=')) {
                    return make_token(TOKEN_SHIFT_LEFT_EQUAL, start, lexer->cursor, loc);
                }
                return make_token(TOKEN_SHIFT_LEFT, start, lexer->cursor, loc);
            }
            if (match_char(lexer, '=')) {
                return make_token(TOKEN_LESS_EQUAL, start, lexer->cursor, loc);
            }
            return make_token(TOKEN_LESS, start, lexer->cursor, loc);

        case '>':
            if (match_char(lexer, '>')) {
                if (match_char(lexer, '=')) {
                    return make_token(TOKEN_SHIFT_RIGHT_EQUAL, start, lexer->cursor, loc);
                }
                return make_token(TOKEN_SHIFT_RIGHT, start, lexer->cursor, loc);
            }
            if (match_char(lexer, '=')) {
                return make_token(TOKEN_GREATER_EQUAL, start, lexer->cursor, loc);
            }
            return make_token(TOKEN_GREATER, start, lexer->cursor, loc);

        default:
            diagnostic_report_error(lexer->diagnostics, loc,
                                    "unexpected character in source file");
            return make_token(TOKEN_INVALID, start, lexer->cursor, loc);
    }
}
