#ifndef TYPE_SYSTEM_H
#define TYPE_SYSTEM_H

#include "compiler_types.h"
#include "syntax_tree.h"

typedef enum SemanticTypeKind {
    SEM_TYPE_VOID = 0,
    SEM_TYPE_BOOL,
    SEM_TYPE_INTEGER,
    SEM_TYPE_COMPTIME_INT,
    SEM_TYPE_POINTER,
    SEM_TYPE_ARRAY,
    SEM_TYPE_SLICE,
    SEM_TYPE_STRUCT,
    SEM_TYPE_ENUM,
    SEM_TYPE_FUNCTION
} SemanticTypeKind;

typedef struct SemanticStructField {
    StringSlice name;
    SemanticType *field_type;
    uint32_t_c89 byte_offset;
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
            PointerKind pointer_kind;
            bool_c89 is_const;
            bool_c89 has_zero_sentinel;
            SemanticType *element_type;
        } pointer;
        struct {
            uint32_t_c89 length;
            bool_c89 has_zero_sentinel;
            SemanticType *element_type;
        } array;
        struct {
            bool_c89 is_const;
            SemanticType *element_type;
        } slice;
        struct {
            bool_c89 is_extern;
            bool_c89 is_packed;
            SemanticStructField *first_field;
            uint32_t_c89 field_count;
        } struct_type;
        struct {
            SemanticType *backing_type;
            SemanticEnumVariant *first_variant;
            uint32_t_c89 variant_count;
        } enum_type;
        struct {
            SemanticParamType *first_param;
            uint32_t_c89 param_count;
            SemanticType *return_type;
        } function;
    } data;
};

#endif /* TYPE_SYSTEM_H */
