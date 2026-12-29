#ifndef COMPILER_TYPES_H
#define COMPILER_TYPES_H

#include <stddef.h>

/*
 * Fixed-width integer types for strict ANSI C89 on 32-bit PowerPC AIX 4.3
 * and 64-bit host platforms (ILP32, LP64, LLP64).
 */
typedef signed char        int8_t_c89;
typedef unsigned char      uint8_t_c89;
typedef short              int16_t_c89;
typedef unsigned short     uint16_t_c89;
typedef int                int32_t_c89;
typedef unsigned int       uint32_t_c89;

typedef int                bool_c89;
#define BOOL_FALSE         0
#define BOOL_TRUE          1

/*
 * String slice referencing source buffer or arena-allocated storage.
 * Not guaranteed to be null-terminated.
 */
typedef struct StringSlice {
    const char *data;
    size_t length;
} StringSlice;

/*
 * Source file location for diagnostics and syntax tree nodes.
 */
typedef struct SourceLocation {
    const char *file_path;
    uint32_t_c89 line_number;
    uint32_t_c89 column_number;
} SourceLocation;

#endif /* COMPILER_TYPES_H */
