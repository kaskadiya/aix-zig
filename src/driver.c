#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "compiler_types.h"
#include "diagnostic.h"
#include "lexer.h"
#include "memory_arena.h"
#include "parser.h"
#include "powerpc_emitter.h"
#include "powerpc_optimizer.h"
#include "semantic_analyzer.h"

typedef enum DriverMode {
    DRIVER_MODE_BUILD_EXE = 0,
    DRIVER_MODE_BUILD_OBJ,
    DRIVER_MODE_BUILD_LIB,
    DRIVER_MODE_EMIT_ASM,
    DRIVER_MODE_RUN_EXE,
    DRIVER_MODE_RUN_TEST,
    DRIVER_MODE_BUILD_SYSTEM
} DriverMode;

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
            "Usage: %s [command] [options] input_file.zig\n"
            "Commands:\n"
            "  build             Execute a project build.zig script\n"
            "  build-exe         Compile and link an AIX 4.3 executable (default)\n"
            "  build-obj         Compile and assemble an XCOFF object file (.o)\n"
            "  build-lib         Compile and archive a static XCOFF library (.a)\n"
            "  run               Build and execute the program immediately\n"
            "  test              Build and execute 'test' blocks immediately\n"
            "  version           Display compiler version information\n",
            program_name);
    fprintf(stderr,
            "Options:\n"
            "  -S                Emit AIX PowerPC assembly only\n"
            "  -c                Assemble XCOFF object file only (same as build-obj)\n"
            "  --test            Build native test runner for 'test' blocks\n"
            "  -o output_file    Specify output path\n"
            "  -O <mode>         Optimization: Debug, ReleaseSafe, ReleaseFast, ReleaseSmall\n");
    fprintf(stderr,
            "  -O0/-O1/-O2       Optimization level (0=Debug, 1/2=ReleaseSafe)\n"
            "  -L<dir>           Add library search directory for AIX ld\n"
            "  -l<name>          Link against library (e.g. -lm)\n"
            "  --zig-lib-dir <d> Specify standard library directory for @import(\"std\")\n"
            "  -h, --help        Display this usage summary\n");
    fprintf(stderr,
            "Build Options (for 'build' command):\n"
            "  [step]            Named build step (default: install)\n"
            "  -Doptimize=<m>    Debug, ReleaseSafe, ReleaseFast, or ReleaseSmall\n"
            "  --build-file <p>  Path to build.zig (default: build.zig)\n"
            "  --prefix <dir>    Install prefix directory (default: zig-out)\n");
}

static void write_zig_escaped_string(FILE *fp, const char *str) {
    const char *p = str;
    fputc('"', fp);
    while (*p != '\0') {
        if (*p == '\\' || *p == '"') {
            fputc('\\', fp);
        }
        fputc(*p, fp);
        p += 1;
    }
    fputc('"', fp);
}

static int generate_build_runner_source(const char *build_file_path,
                                        const char *compiler_path,
                                        const char *prefix_dir,
                                        const char *optimize_mode_name,
                                        const char *requested_step,
                                        const char *std_lib_dir,
                                        char *out_runner_path,
                                        size_t out_runner_cap) {
    const char *last_slash = NULL;
    const char *p = build_file_path;
    const char *base_name;
    size_t dir_len = 0U;
    FILE *fp;

    while (*p != '\0') {
        if (*p == '/' || *p == '\\') {
            last_slash = p;
        }
        p += 1;
    }

    if (last_slash != NULL) {
        dir_len = (size_t)(last_slash - build_file_path) + 1U;
        base_name = last_slash + 1;
    } else {
        base_name = build_file_path;
    }

    if (dir_len + 28U >= out_runner_cap) {
        fprintf(stderr, "zig_compiler: build file path too long\n");
        return 1;
    }

    if (dir_len > 0U) {
        memcpy(out_runner_path, build_file_path, dir_len);
    }
    strcpy(out_runner_path + dir_len, ".zig_build_runner_tmp.zig");

    fp = fopen(out_runner_path, "wb");
    if (fp == NULL) {
        fprintf(stderr, "zig_compiler: failed to create temporary build runner '%s'\n", out_runner_path);
        out_runner_path[0] = '\0';
        return 1;
    }

    fprintf(fp, "const std = @import(\"std\");\n");
    fprintf(fp, "const user_build = @import(");
    write_zig_escaped_string(fp, base_name);
    fprintf(fp, ");\n\n");
    fprintf(fp, "pub fn main() i32 {\n");
    fprintf(fp, "    var b: std.Build.Builder = std.Build.Builder.init(");
    write_zig_escaped_string(fp, compiler_path);
    fprintf(fp, ", ");
    write_zig_escaped_string(fp, prefix_dir);
    fprintf(fp, ", std.Build.OptimizeMode.%s, ", optimize_mode_name);
    write_zig_escaped_string(fp, requested_step);
    fprintf(fp, ", ");
    write_zig_escaped_string(fp, (std_lib_dir != NULL) ? std_lib_dir : "");
    fprintf(fp, ");\n");
    fprintf(fp, "    user_build.build(&b);\n");
    fprintf(fp, "    return b.execute();\n");
    fprintf(fp, "}\n");
    fclose(fp);
    return 0;
}

static int normalize_system_exit_code(int raw_status) {
    if (raw_status < 0) {
        return 1;
    }
    if ((raw_status & 0xFF) == 0) {
        return (raw_status >> 8) & 0xFF;
    }
    return raw_status & 0xFF;
}

static int invoke_aix_assembler(const char *asm_path, const char *obj_path) {
    char command[1024];
    int status;

    if (strlen(asm_path) + strlen(obj_path) + 32U >= sizeof(command)) {
        fprintf(stderr, "zig_compiler: assembler command too long\n");
        return 1;
    }
    sprintf(command, "as -m604 -o %s %s", obj_path, asm_path);
    status = system(command);
    if (status != 0) {
        fprintf(stderr, "zig_compiler: AIX assembler failed (status %d)\n", status);
        return 1;
    }
    return 0;
}

static int invoke_aix_archiver(const char *obj_path, const char *lib_path) {
    char command[1024];
    int status;

    if (strlen(obj_path) + strlen(lib_path) + 32U >= sizeof(command)) {
        fprintf(stderr, "zig_compiler: archiver command too long\n");
        return 1;
    }
    remove(lib_path);
    sprintf(command, "ar rcs %s %s", lib_path, obj_path);
    status = system(command);
    if (status != 0) {
        fprintf(stderr, "zig_compiler: AIX archiver failed (status %d)\n", status);
        return 1;
    }
    return 0;
}

static int invoke_aix_linker(const char *obj_path,
                             const char *output_path,
                             const char *extra_ld_flags) {
    char command[2048];
    int status;

    if (strlen(output_path) + strlen(obj_path) + strlen(extra_ld_flags) + 64U >= sizeof(command)) {
        fprintf(stderr, "zig_compiler: linker command too long\n");
        return 1;
    }
    sprintf(command, "ld -o %s /lib/crt0.o %s%s -lc", output_path, obj_path, extra_ld_flags);
    status = system(command);
    if (status != 0) {
        fprintf(stderr, "zig_compiler: AIX linker failed (status %d)\n", status);
        return 1;
    }
    return 0;
}

static void append_ld_flag(char *buf, size_t buf_cap, const char *prefix, const char *val) {
    size_t cur_len = strlen(buf);
    size_t add_len = 1U + strlen(prefix) + strlen(val);
    if (cur_len + add_len + 1U < buf_cap) {
        sprintf(buf + cur_len, " %s%s", prefix, val);
    }
}

int main(int argc, char **argv) {
    DriverMode mode = DRIVER_MODE_BUILD_EXE;
    const char *input_path = NULL;
    const char *output_path = NULL;
    const char *std_lib_dir = NULL;
    bool_c89 emit_test_runner = BOOL_FALSE;
    bool_c89 enable_optimizer = BOOL_FALSE;
    bool_c89 strip_safety_checks = BOOL_FALSE;
    bool_c89 build_emit_asm_only = BOOL_FALSE;
    bool_c89 is_build_runner = BOOL_FALSE;
    const char *build_file_path = "build.zig";
    const char *build_prefix_dir = "zig-out";
    const char *build_step_name = "install";
    const char *build_optimize_name = "Debug";
    char generated_runner_path[512];
    char extra_ld_flags[1024];
    int i = 1;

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
    char obj_path_buffer[520];
    const char *asm_path;
    const char *final_out;
    FILE *asm_file;
    int exit_code = 0;

    extra_ld_flags[0] = '\0';
    generated_runner_path[0] = '\0';

    if (argc >= 2) {
        if (strcmp(argv[1], "build") == 0) {
            mode = DRIVER_MODE_BUILD_SYSTEM;
            i = 2;
        } else if (strcmp(argv[1], "build-exe") == 0) {
            mode = DRIVER_MODE_BUILD_EXE;
            i = 2;
        } else if (strcmp(argv[1], "build-obj") == 0) {
            mode = DRIVER_MODE_BUILD_OBJ;
            i = 2;
        } else if (strcmp(argv[1], "build-lib") == 0) {
            mode = DRIVER_MODE_BUILD_LIB;
            i = 2;
        } else if (strcmp(argv[1], "run") == 0) {
            mode = DRIVER_MODE_RUN_EXE;
            i = 2;
        } else if (strcmp(argv[1], "test") == 0) {
            mode = DRIVER_MODE_RUN_TEST;
            emit_test_runner = BOOL_TRUE;
            i = 2;
        } else if (strcmp(argv[1], "version") == 0 || strcmp(argv[1], "--version") == 0) {
            printf("zig_compiler 0.17.1 (AIX 4.3 PowerPC 604)\n");
            return 0;
        }
    }

    if (mode == DRIVER_MODE_BUILD_SYSTEM) {
        for (; i < argc; i += 1) {
            if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
                print_usage(argv[0]);
                return 0;
            } else if (strcmp(argv[i], "-S") == 0) {
                build_emit_asm_only = BOOL_TRUE;
            } else if (strcmp(argv[i], "-o") == 0) {
                if (i + 1 >= argc) {
                    print_usage(argv[0]);
                    return 1;
                }
                output_path = argv[++i];
            } else if (strcmp(argv[i], "--build-file") == 0) {
                if (i + 1 >= argc) {
                    print_usage(argv[0]);
                    return 1;
                }
                build_file_path = argv[++i];
            } else if (strcmp(argv[i], "--prefix") == 0) {
                if (i + 1 >= argc) {
                    print_usage(argv[0]);
                    return 1;
                }
                build_prefix_dir = argv[++i];
            } else if (strcmp(argv[i], "--zig-lib-dir") == 0) {
                if (i + 1 >= argc) {
                    print_usage(argv[0]);
                    return 1;
                }
                std_lib_dir = argv[++i];
            } else if (strncmp(argv[i], "-Doptimize=", 11U) == 0) {
                const char *om = argv[i] + 11;
                if (strcmp(om, "Debug") == 0 || strcmp(om, "ReleaseSafe") == 0 ||
                    strcmp(om, "ReleaseFast") == 0 || strcmp(om, "ReleaseSmall") == 0) {
                    build_optimize_name = om;
                } else {
                    fprintf(stderr, "zig_compiler: unrecognized -Doptimize value '%s'\n", om);
                    return 1;
                }
            } else if (argv[i][0] == '-') {
                fprintf(stderr, "zig_compiler: unrecognized build option '%s'\n", argv[i]);
                print_usage(argv[0]);
                return 1;
            } else {
                build_step_name = argv[i];
            }
        }

        if (generate_build_runner_source(build_file_path,
                                         argv[0],
                                         build_prefix_dir,
                                         build_optimize_name,
                                         build_step_name,
                                         std_lib_dir,
                                         generated_runner_path,
                                         sizeof(generated_runner_path)) != 0) {
            return 1;
        }
        input_path = generated_runner_path;
        is_build_runner = BOOL_TRUE;
        mode = build_emit_asm_only ? DRIVER_MODE_EMIT_ASM : DRIVER_MODE_RUN_EXE;
    } else {
    for (; i < argc; i += 1) {
        if (strcmp(argv[i], "-S") == 0) {
            mode = DRIVER_MODE_EMIT_ASM;
        } else if (strcmp(argv[i], "-c") == 0) {
            mode = DRIVER_MODE_BUILD_OBJ;
        } else if (strcmp(argv[i], "--test") == 0) {
            emit_test_runner = BOOL_TRUE;
        } else if (strcmp(argv[i], "-O0") == 0 || strcmp(argv[i], "-ODebug") == 0) {
            enable_optimizer = BOOL_FALSE;
            strip_safety_checks = BOOL_FALSE;
        } else if (strcmp(argv[i], "-O1") == 0 || strcmp(argv[i], "-O2") == 0 ||
                   strcmp(argv[i], "-OReleaseSafe") == 0) {
            enable_optimizer = BOOL_TRUE;
            strip_safety_checks = BOOL_FALSE;
        } else if (strcmp(argv[i], "-OReleaseFast") == 0 || strcmp(argv[i], "-OReleaseSmall") == 0) {
            enable_optimizer = BOOL_TRUE;
            strip_safety_checks = BOOL_TRUE;
        } else if (strcmp(argv[i], "-O") == 0) {
            const char *omode;
            if (i + 1 >= argc) {
                print_usage(argv[0]);
                return 1;
            }
            omode = argv[++i];
            if (strcmp(omode, "Debug") == 0 || strcmp(omode, "0") == 0) {
                enable_optimizer = BOOL_FALSE;
                strip_safety_checks = BOOL_FALSE;
            } else if (strcmp(omode, "ReleaseSafe") == 0 || strcmp(omode, "1") == 0 || strcmp(omode, "2") == 0) {
                enable_optimizer = BOOL_TRUE;
                strip_safety_checks = BOOL_FALSE;
            } else if (strcmp(omode, "ReleaseFast") == 0 || strcmp(omode, "ReleaseSmall") == 0) {
                enable_optimizer = BOOL_TRUE;
                strip_safety_checks = BOOL_TRUE;
            } else {
                fprintf(stderr, "zig_compiler: unrecognized optimization mode '%s'\n", omode);
                return 1;
            }
        } else if (strcmp(argv[i], "-o") == 0) {
            if (i + 1 >= argc) {
                print_usage(argv[0]);
                return 1;
            }
            output_path = argv[++i];
        } else if (strcmp(argv[i], "--zig-lib-dir") == 0) {
            if (i + 1 >= argc) {
                print_usage(argv[0]);
                return 1;
            }
            std_lib_dir = argv[++i];
        } else if (strcmp(argv[i], "-L") == 0) {
            if (i + 1 >= argc) {
                print_usage(argv[0]);
                return 1;
            }
            append_ld_flag(extra_ld_flags, sizeof(extra_ld_flags), "-L", argv[++i]);
        } else if (argv[i][0] == '-' && argv[i][1] == 'L' && argv[i][2] != '\0') {
            append_ld_flag(extra_ld_flags, sizeof(extra_ld_flags), "-L", argv[i] + 2);
        } else if (strcmp(argv[i], "-l") == 0) {
            if (i + 1 >= argc) {
                print_usage(argv[0]);
                return 1;
            }
            append_ld_flag(extra_ld_flags, sizeof(extra_ld_flags), "-l", argv[++i]);
        } else if (argv[i][0] == '-' && argv[i][1] == 'l' && argv[i][2] != '\0') {
            append_ld_flag(extra_ld_flags, sizeof(extra_ld_flags), "-l", argv[i] + 2);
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
    }

    if (input_path == NULL) {
        print_usage(argv[0]);
        return 1;
    }

    source_buffer = read_entire_file(input_path, &source_length);
    if (source_buffer == NULL) {
        if (generated_runner_path[0] != '\0') {
            remove(generated_runner_path);
        }
        return 1;
    }

    memory_arena_initialize(&arena, 65536U);
    diagnostic_initialize(&diagnostics);

    lexer_initialize(&lexer, input_path, source_buffer, source_length, &diagnostics);
    parser_initialize(&parser, &lexer, &arena, &diagnostics);
    unit = parser_parse_translation_unit(&parser, input_path);

    if (diagnostics.error_count == 0U) {
        semantic_analyzer_initialize(&analyzer, &arena, &diagnostics);
        analyzer.std_lib_path = std_lib_dir;
        semantic_analyzer_analyze_unit(&analyzer, unit);
    }

    if (diagnostics.error_count > 0U) {
        fprintf(stderr, "zig_compiler: compilation terminated with %lu error(s)\n",
                (unsigned long)diagnostics.error_count);
        memory_arena_release(&arena);
        free(source_buffer);
        if (generated_runner_path[0] != '\0') {
            remove(generated_runner_path);
        }
        return 1;
    }

    if (mode == DRIVER_MODE_EMIT_ASM) {
        final_out = (output_path != NULL) ? output_path : "output.s";
        asm_path = final_out;
    } else {
        if (mode == DRIVER_MODE_BUILD_OBJ) {
            final_out = (output_path != NULL) ? output_path : "output.o";
        } else if (mode == DRIVER_MODE_BUILD_LIB) {
            final_out = (output_path != NULL) ? output_path : "liboutput.a";
        } else if (is_build_runner) {
            final_out = (output_path != NULL) ? output_path : "/tmp/zig_build_runner_tmp";
        } else if (mode == DRIVER_MODE_RUN_TEST) {
            final_out = (output_path != NULL) ? output_path : "/tmp/zig_test_tmp";
        } else if (mode == DRIVER_MODE_RUN_EXE) {
            final_out = (output_path != NULL) ? output_path : "/tmp/zig_run_tmp";
        } else {
            final_out = (output_path != NULL) ? output_path : "a.out";
        }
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
    emitter.strip_safety_checks = strip_safety_checks;
    emitter.enable_regalloc = enable_optimizer;
    powerpc_emitter_emit_unit(&emitter, unit);
    fclose(asm_file);

    if (diagnostics.error_count == 0U && enable_optimizer) {
        if (!powerpc_optimizer_optimize_file(asm_path, NULL)) {
            fprintf(stderr, "zig_compiler: peephole optimizer failed\n");
            exit_code = 1;
        }
    }

    if (diagnostics.error_count > 0U || exit_code != 0) {
        if (diagnostics.error_count > 0U) {
            fprintf(stderr, "zig_compiler: code generation failed with %lu error(s)\n",
                    (unsigned long)diagnostics.error_count);
        }
        exit_code = 1;
    } else if (mode == DRIVER_MODE_BUILD_OBJ) {
        exit_code = invoke_aix_assembler(asm_path, final_out);
        if (exit_code == 0) {
            remove(asm_path);
        }
    } else if (mode == DRIVER_MODE_BUILD_LIB) {
        sprintf(obj_path_buffer, "%s.o", final_out);
        exit_code = invoke_aix_assembler(asm_path, obj_path_buffer);
        if (exit_code == 0) {
            exit_code = invoke_aix_archiver(obj_path_buffer, final_out);
            remove(obj_path_buffer);
            remove(asm_path);
        }
    } else if (mode == DRIVER_MODE_BUILD_EXE ||
               mode == DRIVER_MODE_RUN_EXE ||
               mode == DRIVER_MODE_RUN_TEST) {
        sprintf(obj_path_buffer, "%s.o", asm_path);
        exit_code = invoke_aix_assembler(asm_path, obj_path_buffer);
        if (exit_code == 0) {
            exit_code = invoke_aix_linker(obj_path_buffer, final_out, extra_ld_flags);
            remove(obj_path_buffer);
            remove(asm_path);
        }
        if (exit_code == 0 && (mode == DRIVER_MODE_RUN_EXE || mode == DRIVER_MODE_RUN_TEST)) {
            int run_status = system(final_out);
            exit_code = normalize_system_exit_code(run_status);
            if (output_path == NULL) {
                remove(final_out);
            }
        }
    }

    memory_arena_release(&arena);
    free(source_buffer);
    if (generated_runner_path[0] != '\0') {
        remove(generated_runner_path);
    }
    return exit_code;
}
