#ifndef SYNTAX_TREE_H
#define SYNTAX_TREE_H

#include "compiler_types.h"
#include "token.h"

typedef struct TypeExpression TypeExpression;
typedef struct Expression Expression;
typedef struct Statement Statement;
typedef struct Declaration Declaration;
typedef struct SemanticType SemanticType;
typedef struct SymbolEntry SymbolEntry;

/* --------------------------------------------------------------------------
 * Type expressions
 * -------------------------------------------------------------------------- */

typedef enum TypeExpressionKind {
    TYPE_EXPR_NAMED = 0,
    TYPE_EXPR_POINTER,
    TYPE_EXPR_SLICE,
    TYPE_EXPR_ARRAY,
    TYPE_EXPR_STRUCT,
    TYPE_EXPR_ENUM
} TypeExpressionKind;

typedef enum PointerKind {
    POINTER_SINGLE = 0,       /* *T */
    POINTER_MANY,             /* [*]T */
    POINTER_C                 /* [*c]T */
} PointerKind;

typedef struct StructFieldDecl {
    StringSlice name;
    TypeExpression *type_expr;
    SourceLocation location;
    struct StructFieldDecl *next;
} StructFieldDecl;

typedef struct EnumVariantDecl {
    StringSlice name;
    Expression *value_expr; /* optional */
    SourceLocation location;
    struct EnumVariantDecl *next;
} EnumVariantDecl;

struct TypeExpression {
    TypeExpressionKind kind;
    SourceLocation location;
    SemanticType *resolved_type;
    union {
        struct {
            StringSlice name;
        } named;
        struct {
            PointerKind pointer_kind;
            bool_c89 is_const;
            bool_c89 has_zero_sentinel;
            TypeExpression *element_type;
        } pointer;
        struct {
            bool_c89 is_const;
            TypeExpression *element_type;
        } slice;
        struct {
            Expression *length_expr;
            bool_c89 has_zero_sentinel;
            TypeExpression *element_type;
        } array;
        struct {
            bool_c89 is_extern;
            bool_c89 is_packed;
            StructFieldDecl *first_field;
            uint32_t_c89 field_count;
        } struct_type;
        struct {
            TypeExpression *backing_type; /* optional */
            EnumVariantDecl *first_variant;
            uint32_t_c89 variant_count;
        } enum_type;
    } data;
};

/* --------------------------------------------------------------------------
 * Expressions
 * -------------------------------------------------------------------------- */

typedef enum ExpressionKind {
    EXPR_INTEGER_LITERAL = 0,
    EXPR_CHARACTER_LITERAL,
    EXPR_STRING_LITERAL,
    EXPR_BOOLEAN_LITERAL,
    EXPR_UNDEFINED_LITERAL,
    EXPR_NULL_LITERAL,
    EXPR_IDENTIFIER,
    EXPR_ENUM_LITERAL,
    EXPR_UNARY,
    EXPR_BINARY,
    EXPR_CALL,
    EXPR_BUILTIN_CALL,
    EXPR_INDEX,
    EXPR_FIELD_ACCESS,
    EXPR_DEREFERENCE,
    EXPR_IF,
    EXPR_STRUCT_INITIALIZER,
    EXPR_ARRAY_INITIALIZER
} ExpressionKind;

typedef enum UnaryOperator {
    UNARY_NEGATE = 0,
    UNARY_NEGATE_WRAP,
    UNARY_LOGICAL_NOT,
    UNARY_BITWISE_NOT,
    UNARY_ADDRESS_OF
} UnaryOperator;

typedef enum BinaryOperator {
    BINARY_ADD = 0,
    BINARY_ADD_WRAP,
    BINARY_SUBTRACT,
    BINARY_SUBTRACT_WRAP,
    BINARY_MULTIPLY,
    BINARY_MULTIPLY_WRAP,
    BINARY_DIVIDE,
    BINARY_REMAINDER,
    BINARY_BITWISE_AND,
    BINARY_BITWISE_OR,
    BINARY_BITWISE_XOR,
    BINARY_SHIFT_LEFT,
    BINARY_SHIFT_RIGHT,
    BINARY_EQUAL,
    BINARY_NOT_EQUAL,
    BINARY_LESS,
    BINARY_LESS_EQUAL,
    BINARY_GREATER,
    BINARY_GREATER_EQUAL,
    BINARY_LOGICAL_AND,
    BINARY_LOGICAL_OR
} BinaryOperator;

typedef struct ExpressionListItem {
    Expression *expression;
    struct ExpressionListItem *next;
} ExpressionListItem;

typedef struct FieldInitializer {
    StringSlice field_name;
    Expression *value;
    SourceLocation location;
    struct FieldInitializer *next;
} FieldInitializer;

struct Expression {
    ExpressionKind kind;
    SourceLocation location;
    SemanticType *resolved_type;
    union {
        struct {
            uint32_t_c89 value;
            bool_c89 is_negative;
        } integer_literal;
        struct {
            uint8_t_c89 value;
        } character_literal;
        struct {
            const char *bytes;
            size_t length;
        } string_literal;
        struct {
            bool_c89 value;
        } boolean_literal;
        struct {
            StringSlice name;
            SymbolEntry *resolved_symbol;
        } identifier;
        struct {
            StringSlice name;
            int32_t_c89 resolved_value;
        } enum_literal;
        struct {
            UnaryOperator op;
            Expression *operand;
        } unary;
        struct {
            BinaryOperator op;
            Expression *left;
            Expression *right;
        } binary;
        struct {
            Expression *callee;
            ExpressionListItem *first_arg;
            uint32_t_c89 arg_count;
        } call;
        struct {
            StringSlice builtin_name;
            TypeExpression *type_arg; /* used by @as, @sizeOf, @alignOf, @fromBackingInt */
            ExpressionListItem *first_arg;
            uint32_t_c89 arg_count;
        } builtin_call;
        struct {
            Expression *base;
            Expression *index;
        } index_access;
        struct {
            Expression *base;
            StringSlice field_name;
            int32_t_c89 resolved_offset;
        } field_access;
        struct {
            Expression *operand;
        } dereference;
        struct {
            Expression *condition;
            Expression *then_expr;
            Expression *else_expr;
        } if_expr;
        struct {
            TypeExpression *type_expr; /* NULL for anonymous .{ ... } */
            FieldInitializer *first_field;
            uint32_t_c89 field_count;
        } struct_init;
        struct {
            TypeExpression *type_expr; /* NULL for anonymous .{ ... } */
            ExpressionListItem *first_elem;
            uint32_t_c89 elem_count;
        } array_init;
    } data;
};

/* --------------------------------------------------------------------------
 * Statements
 * -------------------------------------------------------------------------- */

typedef enum StatementKind {
    STMT_BLOCK = 0,
    STMT_VARIABLE_DECL,
    STMT_ASSIGNMENT,
    STMT_EXPRESSION,
    STMT_IF,
    STMT_WHILE,
    STMT_RETURN,
    STMT_BREAK,
    STMT_CONTINUE,
    STMT_DEFER
} StatementKind;

typedef enum AssignmentOperator {
    ASSIGN_SIMPLE = 0,
    ASSIGN_ADD,
    ASSIGN_ADD_WRAP,
    ASSIGN_SUBTRACT,
    ASSIGN_SUBTRACT_WRAP,
    ASSIGN_MULTIPLY,
    ASSIGN_MULTIPLY_WRAP,
    ASSIGN_DIVIDE,
    ASSIGN_REMAINDER,
    ASSIGN_BITWISE_AND,
    ASSIGN_BITWISE_OR,
    ASSIGN_BITWISE_XOR,
    ASSIGN_SHIFT_LEFT,
    ASSIGN_SHIFT_RIGHT
} AssignmentOperator;

struct Statement {
    StatementKind kind;
    SourceLocation location;
    struct Statement *next;
    union {
        struct {
            Statement *first_stmt;
        } block;
        struct {
            bool_c89 is_const;
            StringSlice name;
            TypeExpression *type_expr; /* optional */
            Expression *initializer;
            SymbolEntry *resolved_symbol;
        } var_decl;
        struct {
            AssignmentOperator op;
            Expression *target;
            Expression *value;
        } assignment;
        struct {
            Expression *expression;
        } expr_stmt;
        struct {
            Expression *condition;
            Statement *then_branch;
            Statement *else_branch; /* optional */
        } if_stmt;
        struct {
            Expression *condition;
            Statement *continue_stmt; /* optional : (i += 1) */
            Statement *body;
        } while_stmt;
        struct {
            Expression *value; /* optional */
        } return_stmt;
        struct {
            Statement *deferred_stmt;
        } defer_stmt;
    } data;
};

/* --------------------------------------------------------------------------
 * Top-level declarations
 * -------------------------------------------------------------------------- */

typedef enum LinkageKind {
    LINKAGE_INTERNAL = 0,
    LINKAGE_EXPORT,
    LINKAGE_EXTERN
} LinkageKind;

typedef struct ParameterDecl {
    StringSlice name;
    TypeExpression *type_expr;
    SourceLocation location;
    SymbolEntry *resolved_symbol;
    struct ParameterDecl *next;
} ParameterDecl;

typedef enum DeclarationKind {
    DECL_FUNCTION = 0,
    DECL_VARIABLE,
    DECL_TYPE_ALIAS
} DeclarationKind;

struct Declaration {
    DeclarationKind kind;
    bool_c89 is_public;
    LinkageKind linkage;
    StringSlice name;
    SourceLocation location;
    SymbolEntry *resolved_symbol;
    struct Declaration *next;
    union {
        struct {
            ParameterDecl *first_param;
            uint32_t_c89 param_count;
            TypeExpression *return_type;
            Statement *body; /* NULL for extern fn */
            int32_t_c89 local_frame_bytes;
        } function;
        struct {
            bool_c89 is_const;
            TypeExpression *type_expr;
            Expression *initializer;
        } variable;
        struct {
            TypeExpression *aliased_type;
        } type_alias;
    } data;
};

typedef struct TranslationUnit {
    const char *file_path;
    Declaration *first_decl;
    uint32_t_c89 decl_count;
} TranslationUnit;

#endif /* SYNTAX_TREE_H */
