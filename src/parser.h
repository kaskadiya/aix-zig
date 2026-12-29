#ifndef PARSER_H
#define PARSER_H

#include "compiler_types.h"
#include "diagnostic.h"
#include "lexer.h"
#include "memory_arena.h"
#include "syntax_tree.h"

typedef struct Parser {
    Lexer *lexer;
    MemoryArena *arena;
    DiagnosticContext *diagnostics;
    Token current;
    Token next;
    bool_c89 has_next;
} Parser;

void parser_initialize(Parser *parser,
                       Lexer *lexer,
                       MemoryArena *arena,
                       DiagnosticContext *diagnostics);

TranslationUnit *parser_parse_translation_unit(Parser *parser,
                                               const char *file_path);

#endif /* PARSER_H */
