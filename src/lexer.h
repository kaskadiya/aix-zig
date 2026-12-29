#ifndef LEXER_H
#define LEXER_H

#include "compiler_types.h"
#include "diagnostic.h"
#include "token.h"

typedef struct Lexer {
    const char *file_path;
    const char *source_begin;
    const char *source_end;
    const char *cursor;
    uint32_t_c89 line_number;
    uint32_t_c89 column_number;
    DiagnosticContext *diagnostics;
} Lexer;

void lexer_initialize(Lexer *lexer,
                      const char *file_path,
                      const char *source_data,
                      size_t source_length,
                      DiagnosticContext *diagnostics);

Token lexer_next_token(Lexer *lexer);

#endif /* LEXER_H */
