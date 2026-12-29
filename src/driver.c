#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "compiler_types.h"
#include "diagnostic.h"
#include "lexer.h"
#include "memory_arena.h"
#include "parser.h"
#include "powerpc_emitter.h"
#include "semantic_analyzer.h"

static char *read_entire_file(const char *path, size_t *out_length) {
    FILE *fp;
    long file_size;
    char *buffer;
    size_t read_count;

    fp = fopen(path, "rb");
    if (fp == NULL) {
        fprintf(stderr, "zig_compiler: failed to open input file '%s'\n", path);
        return NULL;
    }

    if (fseek(fp, 0L, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    file_size = ftell(fp);
    if (file_size < 0L) {
        fclose(fp);
        return NULL;
    }
    if (fseek(fp, 0L, SEEK_SET) != 0) {
        fclose(fp);
        return NULL;
    }

    buffer = (char *)malloc((size_t)file_size + 1U);
    if (buffer == NULL) {
        fclose(fp);
        fprintf(stderr, "zig_compiler: out of memory reading '%s'\n", path);
        return NULL;
    }

    read_count = fread(buffer, 1U, (size_t)file_size, fp);
    fclose(fp);
    buffer[read_count] = '\0';
    *out_length = read_count;
    return buffer;
}

static void print_usage(const char *program_name) {
    fprintf(stderr,
            "Usage: %s [-S] [--test] [-o output_file] input_file.zig\n"
            "  -S              Emit AIX PowerPC assembly only\n"
            "  --test          Build native test runner for 'test' blocks\n"
            "  -o output_file  Specify output path (default: a.out or output.s)\n",
            program_name);
}

static int invoke_aix_assembler_and_linker(const char *asm_path,
                                           const char *output_path) {
    char obj_path[512];
    char command[1024];
    int status;

    if (strlen(asm_path) + 4U >= sizeof(obj_path)) {
        fprintf(stderr, "zig_compiler: output path too long\n");
        return 1;
    }
    sprintf(obj_path, "%s.o", asm_path);

    /* Assemble PowerPC XCOFF object file with AIX as */
    if (strlen(asm_path) + strlen(obj_path) + 32U >= sizeof(command)) {
        fprintf(stderr, "zig_compiler: assembler command too long\n");
        return 1;
    }
    sprintf(command, "as -mppc -o %s %s", obj_path, asm_path);
    status = system(command);
    if (status != 0) {
        fprintf(stderr, "zig_compiler: AIX assembler failed (status %d)\n", status);
        return 1;
    }

    /* Link with AIX C runtime and libc via ld */
    if (strlen(output_path) + strlen(obj_path) + 64U >= sizeof(command)) {
        fprintf(stderr, "zig_compiler: linker command too long\n");
        return 1;
    }
    sprintf(command, "ld -o %s /lib/crt0.o %s -lc", output_path, obj_path);
    status = system(command);
    if (status != 0) {
        fprintf(stderr, "zig_compiler: AIX linker failed (status %d)\n", status);
        return 1;
    }

    remove(obj_path);
    return 0;
}

int main(int argc, char **argv) {
    const char *input_path = NULL;
    const char *output_path = NULL;
    bool_c89 emit_assembly_only = BOOL_FALSE;
    bool_c89 emit_test_runner = BOOL_FALSE;
    int i;

    char *source_buffer = NULL;
    size_t source_length = 0U;
    MemoryArena arena;
    DiagnosticContext diagnostics;
    Lexer lexer;
    Parser parser;
    TranslationUnit *unit;
    SemanticAnalyzer analyzer;
    PowerPcEmitter emitter;
    char asm_path_buffer[512];
    const char *asm_path;
    FILE *asm_file;
    int exit_code = 0;

    for (i = 1; i < argc; i += 1) {
        if (strcmp(argv[i], "-S") == 0) {
            emit_assembly_only = BOOL_TRUE;
        } else if (strcmp(argv[i], "--test") == 0) {
            emit_test_runner = BOOL_TRUE;
        } else if (strcmp(argv[i], "-o") == 0) {
            if (i + 1 >= argc) {
                print_usage(argv[0]);
                return 1;
            }
            output_path = argv[++i];
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "zig_compiler: unrecognized option '%s'\n", argv[i]);
            print_usage(argv[0]);
            return 1;
        } else {
            input_path = argv[i];
        }
    }

    if (input_path == NULL) {
        print_usage(argv[0]);
        return 1;
    }

    source_buffer = read_entire_file(input_path, &source_length);
    if (source_buffer == NULL) {
        return 1;
    }

    memory_arena_initialize(&arena, 65536U);
    diagnostic_initialize(&diagnostics);

    lexer_initialize(&lexer, input_path, source_buffer, source_length, &diagnostics);
    parser_initialize(&parser, &lexer, &arena, &diagnostics);
    unit = parser_parse_translation_unit(&parser, input_path);

    if (diagnostics.error_count == 0U) {
        semantic_analyzer_initialize(&analyzer, &arena, &diagnostics);
        semantic_analyzer_analyze_unit(&analyzer, unit);
    }

    if (diagnostics.error_count > 0U) {
        fprintf(stderr, "zig_compiler: compilation terminated with %lu error(s)\n",
                (unsigned long)diagnostics.error_count);
        memory_arena_release(&arena);
        free(source_buffer);
        return 1;
    }

    if (emit_assembly_only) {
        asm_path = (output_path != NULL) ? output_path : "output.s";
    } else {
        const char *final_out = (output_path != NULL) ? output_path : "a.out";
        if (strlen(final_out) + 4U >= sizeof(asm_path_buffer)) {
            fprintf(stderr, "zig_compiler: output path too long\n");
            memory_arena_release(&arena);
            free(source_buffer);
            return 1;
        }
        sprintf(asm_path_buffer, "%s.s", final_out);
        asm_path = asm_path_buffer;
    }

    asm_file = fopen(asm_path, "wb");
    if (asm_file == NULL) {
        fprintf(stderr, "zig_compiler: failed to open output file '%s'\n", asm_path);
        memory_arena_release(&arena);
        free(source_buffer);
        return 1;
    }

    powerpc_emitter_initialize(&emitter, asm_file, &arena, &diagnostics);
    emitter.emit_test_runner = emit_test_runner;
    powerpc_emitter_emit_unit(&emitter, unit);
    fclose(asm_file);

    if (diagnostics.error_count > 0U) {
        fprintf(stderr, "zig_compiler: code generation failed with %lu error(s)\n",
                (unsigned long)diagnostics.error_count);
        exit_code = 1;
    } else if (!emit_assembly_only) {
        const char *final_out = (output_path != NULL) ? output_path : "a.out";
        exit_code = invoke_aix_assembler_and_linker(asm_path, final_out);
        if (exit_code == 0) {
            remove(asm_path);
        }
    }

    memory_arena_release(&arena);
    free(source_buffer);
    return exit_code;
}
