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
    TYPE_EXPR_QUALIFIED,      /* mod.TypeName */
    TYPE_EXPR_CALL,           /* GenericType(Arg1, ...) */
    TYPE_EXPR_POINTER,
    TYPE_EXPR_SLICE,
    TYPE_EXPR_ARRAY,
    TYPE_EXPR_VECTOR,
    TYPE_EXPR_STRUCT,
    TYPE_EXPR_UNION,
    TYPE_EXPR_ENUM,
    TYPE_EXPR_OPAQUE,
    TYPE_EXPR_OPTIONAL,
    TYPE_EXPR_ERROR_SET,
    TYPE_EXPR_ERROR_UNION,
    TYPE_EXPR_FUNCTION,
    TYPE_EXPR_TYPEOF,
    TYPE_EXPR_THIS,
    TYPE_EXPR_ANYTYPE,
    TYPE_EXPR_SYNTH_TYPE
} TypeExpressionKind;

typedef enum PointerKind {
    POINTER_SINGLE = 0,       /* *T */
    POINTER_MANY,             /* [*]T */
    POINTER_C                 /* [*c]T */
} PointerKind;

typedef struct StructFieldDecl {
    StringSlice name;
    TypeExpression *type_expr;
    Expression *align_expr; /* optional align(N) */
    SourceLocation location;
    struct StructFieldDecl *next;
} StructFieldDecl;

typedef struct EnumVariantDecl {
    StringSlice name;
    Expression *value_expr; /* optional */
    SourceLocation location;
    struct EnumVariantDecl *next;
} EnumVariantDecl;

typedef struct TypeListItem {
    TypeExpression *type_expr;
    struct TypeListItem *next;
} TypeListItem;

typedef struct ExpressionListItem {
    Expression *expression;
    struct ExpressionListItem *next;
} ExpressionListItem;

struct TypeExpression {
    TypeExpressionKind kind;
    SourceLocation location;
    SemanticType *resolved_type;
    union {
        struct {
            StringSlice name;
        } named;
        struct {
            struct TypeExpression *base_module;
            StringSlice module_name;
            StringSlice type_name;
        } qualified;
        struct {
            struct TypeExpression *callee_module;
            StringSlice callee_name;
            ExpressionListItem *first_arg;
            uint32_t_c89 arg_count;
        } type_call;
        struct {
            PointerKind pointer_kind;
            bool_c89 is_const;
            bool_c89 is_volatile;
            bool_c89 has_zero_sentinel;
            Expression *align_expr; /* optional align(N) */
            TypeExpression *element_type;
        } pointer;
        struct {
            bool_c89 is_const;
            bool_c89 has_zero_sentinel;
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
            bool_c89 is_tuple;
            StructFieldDecl *first_field;
            uint32_t_c89 field_count;
            Declaration *first_decl; /* methods and nested decls */
        } struct_type;
        struct {
            bool_c89 is_extern;
            bool_c89 is_tagged_enum; /* union(enum) */
            TypeExpression *tag_enum_type; /* optional explicit union(Tag) */
            StructFieldDecl *first_field;
            uint32_t_c89 field_count;
        } union_type;
        struct {
            TypeExpression *backing_type; /* optional */
            EnumVariantDecl *first_variant;
            uint32_t_c89 variant_count;
        } enum_type;
        struct {
            Declaration *first_decl; /* methods on opaque type */
        } opaque_type;
        struct {
            TypeExpression *child_type;
        } optional_type;
        struct {
            EnumVariantDecl *first_error;
            uint32_t_c89 error_count;
        } error_set;
        struct {
            TypeExpression *error_set_type; /* NULL for inferred !T */
            TypeExpression *payload_type;
        } error_union;
        struct {
            TypeListItem *first_param_type;
            uint32_t_c89 param_count;
            TypeExpression *return_type;
        } function_type;
        struct {
            Expression *target_expr;
        } typeof_type;
    } data;
};

/* --------------------------------------------------------------------------
 * Expressions
 * -------------------------------------------------------------------------- */

typedef enum ExpressionKind {
    EXPR_INTEGER_LITERAL = 0,
    EXPR_FLOAT_LITERAL,
    EXPR_CHARACTER_LITERAL,
    EXPR_STRING_LITERAL,
    EXPR_BOOLEAN_LITERAL,
    EXPR_UNDEFINED_LITERAL,
    EXPR_NULL_LITERAL,
    EXPR_UNREACHABLE,
    EXPR_IDENTIFIER,
    EXPR_ENUM_LITERAL,
    EXPR_ERROR_VALUE,
    EXPR_TYPE_LITERAL,
    EXPR_UNARY,
    EXPR_BINARY,
    EXPR_CALL,
    EXPR_BUILTIN_CALL,
    EXPR_INDEX,
    EXPR_SLICE,
    EXPR_FIELD_ACCESS,
    EXPR_DEREFERENCE,
    EXPR_UNWRAP_OPTIONAL,
    EXPR_ORELSE,
    EXPR_TRY,
    EXPR_CATCH,
    EXPR_IF,
    EXPR_SWITCH,
    EXPR_LABELED_BLOCK,
    EXPR_INLINE_ASM,
    EXPR_COMPTIME,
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
    BINARY_ADD_SAT,
    BINARY_CONCAT,
    BINARY_SUBTRACT,
    BINARY_SUBTRACT_WRAP,
    BINARY_SUBTRACT_SAT,
    BINARY_MULTIPLY,
    BINARY_MULTIPLY_WRAP,
    BINARY_MULTIPLY_SAT,
    BINARY_DIVIDE,
    BINARY_REMAINDER,
    BINARY_BITWISE_AND,
    BINARY_BITWISE_OR,
    BINARY_BITWISE_XOR,
    BINARY_SHIFT_LEFT,
    BINARY_SHIFT_LEFT_SAT,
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

typedef struct FieldInitializer {
    StringSlice field_name;
    Expression *value;
    SourceLocation location;
    struct FieldInitializer *next;
} FieldInitializer;

typedef struct SwitchCaseItem {
    Expression *low_expr;
    Expression *high_expr; /* non-NULL for a...b inclusive range */
    struct SwitchCaseItem *next;
} SwitchCaseItem;

typedef struct SwitchProng {
    bool_c89 is_else;
    SwitchCaseItem *first_case;
    bool_c89 has_capture;
    bool_c89 capture_is_ptr;
    StringSlice capture_name;
    SymbolEntry *capture_symbol;
    Expression *result_expr; /* non-NULL when prong is an expression */
    Statement *result_stmt;  /* non-NULL when prong is a block/statement */
    SourceLocation location;
    struct SwitchProng *next;
} SwitchProng;

typedef struct AsmOperand {
    StringSlice symbolic_name;
    StringSlice constraint;
    bool_c89 is_return_type;
    TypeExpression *return_type_expr;
    Expression *operand_expr;
    struct AsmOperand *next;
} AsmOperand;

struct Expression {
    ExpressionKind kind;
    SourceLocation location;
    SemanticType *resolved_type;
    union {
        struct {
            uint32_t_c89 value_hi;
            uint32_t_c89 value_lo;
            bool_c89 is_negative;
        } integer_literal;
        struct {
            double value;
        } float_literal;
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
            StringSlice name;
            uint32_t_c89 resolved_error_code;
        } error_value;
        struct {
            TypeExpression *type_expr;
        } type_literal;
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
            /* Method call or generic monomorphization resolution */
            bool_c89 is_method_call;
            bool_c89 receiver_needs_address;
            Expression *method_receiver;
            SymbolEntry *resolved_method;
            /* Number of leading comptime args to skip at runtime */
            uint32_t_c89 comptime_arg_mask;
        } call;
        struct {
            StringSlice builtin_name;
            TypeExpression *type_arg; /* used by @as, @sizeOf, @alignOf, @fromBackingInt, @hasDecl, @hasField, @typeInfo */
            ExpressionListItem *first_arg;
            uint32_t_c89 arg_count;
            bool_c89 has_const_bool_result;
            bool_c89 const_bool_result;
            bool_c89 has_const_int_result;
            int32_t_c89 const_int_result;
            SemanticType *typeinfo_subject;
        } builtin_call;
        struct {
            Expression *base;
            Expression *index;
        } index_access;
        struct {
            Expression *base;
            Expression *start_expr; /* optional */
            Expression *end_expr;   /* optional */
        } slice_expr;
        struct {
            Expression *base;
            StringSlice field_name;
            int32_t_c89 resolved_offset;
            SymbolEntry *resolved_method; /* for Type.staticMethod, mod.func, or obj.method */
            SymbolEntry *resolved_module_symbol; /* for mod.var or mod.const */
        } field_access;
        struct {
            Expression *operand;
        } dereference;
        struct {
            Expression *operand;
        } unwrap_optional;
        struct {
            Expression *left;
            Expression *right;
            Statement *fallback_stmt; /* for orelse return / break / unreachable */
        } orelse_expr;
        struct {
            Expression *operand;
        } try_expr;
        struct {
            Expression *left;
            bool_c89 has_capture;
            StringSlice capture_name;
            SymbolEntry *capture_symbol;
            Expression *fallback_expr;
            Statement *fallback_stmt;
        } catch_expr;
        struct {
            Expression *condition;
            bool_c89 has_capture;
            StringSlice capture_name;
            SymbolEntry *capture_symbol;
            Expression *then_expr;
            bool_c89 has_else_capture;
            StringSlice else_capture_name;
            SymbolEntry *else_capture_symbol;
            Expression *else_expr;
        } if_expr;
        struct {
            Expression *subject;
            SwitchProng *first_prong;
        } switch_expr;
        struct {
            StringSlice label;
            Statement *body;
        } labeled_block;
        struct {
            bool_c89 is_volatile;
            const char *template_bytes;
            size_t template_length;
            AsmOperand *first_output;
            AsmOperand *first_input;
        } inline_asm;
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
    STMT_FOR,
    STMT_RETURN,
    STMT_BREAK,
    STMT_CONTINUE,
    STMT_DEFER,
    STMT_ERRDEFER,
    STMT_COMPTIME
} StatementKind;

typedef enum AssignmentOperator {
    ASSIGN_SIMPLE = 0,
    ASSIGN_ADD,
    ASSIGN_ADD_WRAP,
    ASSIGN_ADD_SAT,
    ASSIGN_SUBTRACT,
    ASSIGN_SUBTRACT_WRAP,
    ASSIGN_SUBTRACT_SAT,
    ASSIGN_MULTIPLY,
    ASSIGN_MULTIPLY_WRAP,
    ASSIGN_MULTIPLY_SAT,
    ASSIGN_DIVIDE,
    ASSIGN_REMAINDER,
    ASSIGN_BITWISE_AND,
    ASSIGN_BITWISE_OR,
    ASSIGN_BITWISE_XOR,
    ASSIGN_SHIFT_LEFT,
    ASSIGN_SHIFT_LEFT_SAT,
    ASSIGN_SHIFT_RIGHT
} AssignmentOperator;

struct Statement {
    StatementKind kind;
    SourceLocation location;
    struct Statement *next;
    union {
        struct {
            StringSlice label; /* optional label: { ... } */
            Statement *first_stmt;
        } block;
        struct {
            bool_c89 is_const;
            bool_c89 is_comptime;
            StringSlice name;
            TypeExpression *type_expr; /* optional */
            Expression *align_expr;    /* optional align(N) */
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
            bool_c89 has_capture;
            StringSlice capture_name;
            SymbolEntry *capture_symbol;
            bool_c89 comptime_known;
            bool_c89 comptime_cond_value;
            Statement *then_branch;
            Statement *else_branch; /* optional */
        } if_stmt;
        struct {
            StringSlice label; /* optional outer: while (...) */
            bool_c89 is_inline;
            Expression *condition;
            bool_c89 has_capture;
            StringSlice capture_name;
            SymbolEntry *capture_symbol;
            Statement *continue_stmt; /* optional : (i += 1) */
            Statement *body;
            Statement *unrolled_block;
        } while_stmt;
        struct {
            StringSlice label; /* optional outer: for (...) */
            bool_c89 is_inline;
            bool_c89 is_range;
            Expression *iterable;    /* array/slice, or range start */
            Expression *range_end;   /* non-NULL if is_range */
            bool_c89 has_index_range;
            Expression *index_start; /* optional second input: 0.. */
            StringSlice elem_capture;
            bool_c89 elem_is_ptr;    /* |*elem| */
            bool_c89 has_index_capture;
            StringSlice index_capture;
            SymbolEntry *elem_symbol;
            SymbolEntry *index_symbol;
            int32_t_c89 loop_counter_offset;
            int32_t_c89 loop_limit_offset;
            int32_t_c89 loop_ptr_offset;
            Statement *body;
            Statement *unrolled_block; /* populated for inline for */
        } for_stmt;
        struct {
            Expression *value; /* optional */
        } return_stmt;
        struct {
            StringSlice target_label; /* optional :label */
            Expression *value;        /* optional break :label expr; */
        } break_stmt;
        struct {
            StringSlice target_label; /* optional :label */
        } continue_stmt;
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
    bool_c89 is_comptime;
    bool_c89 is_anytype;
    StringSlice name;
    TypeExpression *type_expr;
    SourceLocation location;
    SymbolEntry *resolved_symbol;
    struct ParameterDecl *next;
} ParameterDecl;

typedef enum DeclarationKind {
    DECL_FUNCTION = 0,
    DECL_VARIABLE,
    DECL_TYPE_ALIAS,
    DECL_TEST
} DeclarationKind;

struct Declaration {
    DeclarationKind kind;
    bool_c89 is_public;
    bool_c89 is_reachable;
    LinkageKind linkage;
    StringSlice name;
    StringSlice emitted_name; /* mangled name for methods/imports/generics */
    SourceLocation location;
    SymbolEntry *resolved_symbol;
    struct Declaration *next;
    union {
        struct {
            ParameterDecl *first_param;
            uint32_t_c89 param_count;
            bool_c89 has_comptime_params;
            bool_c89 body_analyzed;
            TypeExpression *return_type;
            SemanticType *owner_container_type;
            Statement *body; /* NULL for extern fn */
            int32_t_c89 local_frame_bytes;
            int32_t_c89 sret_slot_offset;
        } function;
        struct {
            bool_c89 is_const;
            TypeExpression *type_expr;
            Expression *align_expr; /* optional align(N) */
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
