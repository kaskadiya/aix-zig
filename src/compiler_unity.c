/*
 * Single-translation-unit amalgamation for fast xlc compilation on AIX 4.3.
 * Individual modules remain independently compilable as strict ANSI C89.
 */
#include "memory_arena.c"
#include "diagnostic.c"
#include "lexer.c"
#include "parser.c"
#include "ast_clone.c"
#include "semantic_analyzer.c"
#include "powerpc_emitter.c"
#include "powerpc_optimizer.c"
#include "driver.c"
