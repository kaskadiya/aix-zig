#ifndef AST_CLONE_H
#define AST_CLONE_H

#include "memory_arena.h"
#include "syntax_tree.h"

TypeExpression *ast_clone_type_expr(MemoryArena *arena, const TypeExpression *src);
Expression *ast_clone_expression(MemoryArena *arena, const Expression *src);
Statement *ast_clone_statement(MemoryArena *arena, const Statement *src);
Declaration *ast_clone_declaration(MemoryArena *arena, const Declaration *src);

#endif /* AST_CLONE_H */
