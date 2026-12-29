#ifndef TYPE_SYSTEM_H
#define TYPE_SYSTEM_H

#include "compiler_types.h"
#include "syntax_tree.h"

typedef enum SemanticTypeKind {
    SEM_TYPE_VOID = 0,
    SEM_TYPE_BOOL,
    SEM_TYPE_INTEGER,
    SEM_TYPE_COMPTIME_INT,
    SEM_TYPE_FLOAT,
    SEM_TYPE_COMPTIME_FLOAT,
    SEM_TYPE_TYPE,
    SEM_TYPE_POINTER,
    SEM_TYPE_ARRAY,
    SEM_TYPE_VECTOR,
    SEM_TYPE_SLICE,
    SEM_TYPE_STRUCT,
    SEM_TYPE_UNION,
    SEM_TYPE_ENUM,
    SEM_TYPE_OPAQUE,
    SEM_TYPE_TYPEINFO,
    SEM_TYPE_OPTIONAL,
    SEM_TYPE_ERROR_SET,
    SEM_TYPE_ERROR_UNION,
    SEM_TYPE_FUNCTION,
    SEM_TYPE_MODULE
} SemanticTypeKind;

typedef struct SemanticStructField {
    StringSlice name;
    SemanticType *field_type;
    uint32_t_c89 byte_offset;
    int32_t_c89 tag_value; /* for tagged union fields */
    struct SemanticStructField *next;
} SemanticStructField;

typedef struct SemanticEnumVariant {
    StringSlice name;
    int32_t_c89 value;
    struct SemanticEnumVariant *next;
} SemanticEnumVariant;

typedef struct SemanticParamType {
    SemanticType *param_type;
    struct SemanticParamType *next;
} SemanticParamType;

typedef struct SemanticMethodEntry {
    StringSlice name;
    SymbolEntry *function_symbol;
    Declaration *function_decl;
    struct SemanticMethodEntry *next;
} SemanticMethodEntry;

typedef struct LexicalScope LexicalScope;

struct SemanticType {
    SemanticTypeKind kind;
    uint32_t_c89 size_bytes;
    uint32_t_c89 align_bytes;
    union {
        struct {
            uint32_t_c89 bit_width;
            bool_c89 is_signed;
        } integer;
        struct {
            uint32_t_c89 bit_width; /* 32 or 64 */
        } float_type;
        struct {
            PointerKind pointer_kind;
            bool_c89 is_const;
            bool_c89 is_volatile;
            bool_c89 has_zero_sentinel;
            uint32_t_c89 pointee_align;
            SemanticType *element_type;
        } pointer;
        struct {
            uint32_t_c89 length;
            bool_c89 has_zero_sentinel;
            SemanticType *element_type;
        } array;
        struct {
            bool_c89 is_const;
            bool_c89 has_zero_sentinel;
            SemanticType *element_type;
        } slice;
        struct {
            bool_c89 is_extern;
            bool_c89 is_packed;
            bool_c89 is_tuple;
            StringSlice struct_name;
            SemanticStructField *first_field;
            uint32_t_c89 field_count;
            SemanticMethodEntry *first_method;
        } struct_type;
        struct {
            bool_c89 is_extern;
            bool_c89 is_tagged;
            uint32_t_c89 payload_offset;
            SemanticType *tag_enum_type;
            SemanticStructField *first_field;
            uint32_t_c89 field_count;
        } union_type;
        struct {
            SemanticType *backing_type;
            SemanticEnumVariant *first_variant;
            uint32_t_c89 variant_count;
        } enum_type;
        struct {
            StringSlice opaque_name;
            SemanticMethodEntry *first_method;
        } opaque_type;
        struct {
            SemanticType *inspected_type;
        } typeinfo_type;
        struct {
            SemanticType *child_type;
            bool_c89 is_null_pointer_opt;
            uint32_t_c89 flag_offset;
        } optional_type;
        struct {
            SemanticType *error_set_type;
            SemanticType *payload_type;
            uint32_t_c89 error_code_offset;
        } error_union;
        struct {
            SemanticParamType *first_param;
            uint32_t_c89 param_count;
            SemanticType *return_type;
        } function;
        struct {
            const char *file_path;
            LexicalScope *module_scope;
        } module_type;
    } data;
};

#endif /* TYPE_SYSTEM_H */
