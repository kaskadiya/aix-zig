#!/bin/sh
# Execute native AIX 4.3 verification tests for zig_compiler.
set -eu

COMPILER="${COMPILER:-build/zig_compiler}"
OUT_DIR="build/test_artifacts"
mkdir -p "$OUT_DIR"

PASS_COUNT=0
FAIL_COUNT=0

run_exit_test() {
    test_name="$1"
    source_file="$2"
    expected_status="$3"
    bin_path="$OUT_DIR/$test_name"

    if ! "$COMPILER" -o "$bin_path" "$source_file"; then
        echo "FAIL: $test_name (compilation failed)"
        FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
        return
    fi

    set +e
    "$bin_path"
    actual_status=$?
    set -e

    if [ "$actual_status" -eq "$expected_status" ]; then
        echo "PASS: $test_name (exit $actual_status)"
        PASS_COUNT=`expr "$PASS_COUNT" + 1`
    else
        echo "FAIL: $test_name (expected exit $expected_status, got $actual_status)"
        FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
    fi
}

run_unit_test() {
    test_name="$1"
    source_file="$2"
    bin_path="$OUT_DIR/$test_name"

    if ! "$COMPILER" --test -o "$bin_path" "$source_file"; then
        echo "FAIL: $test_name (test build failed)"
        FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
        return
    fi

    set +e
    "$bin_path"
    actual_status=$?
    set -e

    if [ "$actual_status" -eq 0 ]; then
        echo "PASS: $test_name (unit tests passed)"
        PASS_COUNT=`expr "$PASS_COUNT" + 1`
    else
        echo "FAIL: $test_name (unit tests failed with exit $actual_status)"
        FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
    fi
}

run_reject_test() {
    test_name="$1"
    source_file="$2"
    asm_path="$OUT_DIR/$test_name.s"

    set +e
    "$COMPILER" -S -o "$asm_path" "$source_file" 2>/dev/null
    status=$?
    set -e

    if [ "$status" -ne 0 ]; then
        echo "PASS: $test_name (rejected as expected)"
        PASS_COUNT=`expr "$PASS_COUNT" + 1`
    else
        echo "FAIL: $test_name (expected compilation error)"
        FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
    fi
}

run_exit_test "arithmetic" "tests/test_arithmetic.zig" 42
run_exit_test "control_flow" "tests/test_control_flow.zig" 55
run_exit_test "structs_and_pointers" "tests/test_structs_and_pointers.zig" 30
run_exit_test "c_interop_puts" "tests/test_c_interop.zig" 0
run_exit_test "zig_017_builtins" "tests/test_zig_017_builtins.zig" 17
run_exit_test "switch_expr_and_stmt" "tests/test_switch.zig" 45
run_exit_test "for_loops_and_slices" "tests/test_for_and_slices.zig" 32
run_exit_test "struct_methods" "tests/test_struct_methods.zig" 25
run_exit_test "optionals" "tests/test_optionals.zig" 50
run_exit_test "error_unions_and_errdefer" "tests/test_errors.zig" 32
run_exit_test "function_pointers_and_stack_args" "tests/test_function_pointers.zig" 80
run_exit_test "int64_arithmetic" "tests/test_int64.zig" 50
run_exit_test "floating_point_f32_f64" "tests/test_floats.zig" 40
run_exit_test "unions_and_tagged_unions" "tests/test_unions.zig" 60
run_exit_test "multifile_import" "tests/test_imports.zig" 47
run_exit_test "labeled_blocks_and_loops" "tests/test_labeled_blocks.zig" 48
run_exit_test "comptime_generics" "tests/test_comptime_generics.zig" 55
run_exit_test "comptime_reflection_and_splat" "tests/test_comptime_reflection.zig" 70
run_exit_test "safety_traps_and_unreachable" "tests/test_safety_traps.zig" 40
run_exit_test "comptime_blocks_and_inline_for" "tests/test_comptime_inline_for.zig" 27
run_exit_test "tuples" "tests/test_tuples.zig" 46
run_exit_test "narrow_bitwidth_integers" "tests/test_narrow_ints.zig" 129
run_exit_test "multiline_strings_and_sentinel_slices" "tests/test_strings_and_slices.zig" 24
run_exit_test "typeinfo_and_field" "tests/test_typeinfo_and_field.zig" 78
run_exit_test "opaque_align_volatile" "tests/test_opaque_align_volatile.zig" 53
run_exit_test "inline_powerpc_asm" "tests/test_inline_asm.zig" 57
run_exit_test "struct_sret_by_value" "tests/test_sret_structs.zig" 36
run_exit_test "saturating_arithmetic" "tests/test_saturating_ops.zig" 87
run_exit_test "error_merge_and_noreturn" "tests/test_error_merge_noreturn.zig" 51
run_exit_test "comptime_interpreter_and_inline_while" "tests/test_comptime_eval.zig" 56
run_exit_test "embed_file_and_synth_type" "tests/test_embed_and_synth_type.zig" 62
run_exit_test "int128_arithmetic" "tests/test_int128.zig" 42
run_exit_test "simd_vectors_and_reduce" "tests/test_vectors.zig" 58
run_exit_test "bit_and_math_builtins" "tests/test_bit_and_math_builtins.zig" 85
run_exit_test "known_issues_fixes" "tests/test_known_issues_fixes.zig" 98
run_exit_test "f16_half_precision_floats" "tests/test_f16_floats.zig" 44
run_exit_test "f80_f128_extended_floats" "tests/test_f80_f128_floats.zig" 72
run_exit_test "comptime_pointers_and_aggregates" "tests/test_comptime_aggregates.zig" 84
run_exit_test "issue1_regression_debug" "tests/test_issue1_fixes.zig" 91
run_unit_test "std_unit_tests" "tests/test_unit_blocks.zig"
run_unit_test "std_fmt_heap_posix_tests" "tests/test_std_fmt_heap_posix.zig"
run_unit_test "std_mem_arraylist_fs_tests" "tests/test_std_mem_arraylist_fs.zig"
run_unit_test "std_math_sort_hash_tests" "tests/test_std_math_sort_hash.zig"
run_unit_test "std_hashmap_io_tests" "tests/test_std_hashmap_io.zig"
run_unit_test "std_time_process_net_tests" "tests/test_std_time_process_net.zig"
run_unit_test "std_crypto_json_tests" "tests/test_std_crypto_json.zig"
run_reject_test "zig_017_reject_removed_syntax" "tests/test_zig_017_reject.zig"

# Verify CLI subcommands (build-exe, build-obj, build-lib, run, test) and @import("std")
if "$COMPILER" build-exe -o "$OUT_DIR/cli_std_exe" tests/test_cli_and_std_import.zig; then
    set +e
    "$OUT_DIR/cli_std_exe"
    cli_rc=$?
    set -e
    if [ "$cli_rc" -eq 77 ]; then
        echo "PASS: cli_build_exe_and_std_import (exit 77)"
        PASS_COUNT=`expr "$PASS_COUNT" + 1`
    else
        echo "FAIL: cli_build_exe_and_std_import (expected 77, got $cli_rc)"
        FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
    fi
else
    echo "FAIL: cli_build_exe_and_std_import (build failed)"
    FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
fi

if "$COMPILER" build-obj -o "$OUT_DIR/cli_std_obj.o" tests/test_cli_and_std_import.zig && [ -f "$OUT_DIR/cli_std_obj.o" ]; then
    echo "PASS: cli_build_obj_xcoff"
    PASS_COUNT=`expr "$PASS_COUNT" + 1`
else
    echo "FAIL: cli_build_obj_xcoff"
    FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
fi

if "$COMPILER" build-lib -o "$OUT_DIR/libcli_std.a" tests/test_cli_and_std_import.zig && [ -f "$OUT_DIR/libcli_std.a" ]; then
    echo "PASS: cli_build_lib_archive"
    PASS_COUNT=`expr "$PASS_COUNT" + 1`
else
    echo "FAIL: cli_build_lib_archive"
    FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
fi

set +e
"$COMPILER" run tests/test_cli_and_std_import.zig
run_rc=$?
set -e
if [ "$run_rc" -eq 77 ]; then
    echo "PASS: cli_run_subcommand (exit 77)"
    PASS_COUNT=`expr "$PASS_COUNT" + 1`
else
    echo "FAIL: cli_run_subcommand (expected 77, got $run_rc)"
    FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
fi

if "$COMPILER" test tests/test_unit_blocks.zig; then
    echo "PASS: cli_test_subcommand"
    PASS_COUNT=`expr "$PASS_COUNT" + 1`
else
    echo "FAIL: cli_test_subcommand"
    FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
fi

# Verify PowerPC 604 peephole optimizer modes (-OReleaseSafe and -OReleaseFast)
if "$COMPILER" build-exe -OReleaseSafe -o "$OUT_DIR/opt_cf_safe" tests/test_control_flow.zig; then
    set +e
    "$OUT_DIR/opt_cf_safe"
    opt_rc=$?
    set -e
    if [ "$opt_rc" -eq 55 ]; then
        echo "PASS: opt_release_safe_control_flow (exit 55)"
        PASS_COUNT=`expr "$PASS_COUNT" + 1`
    else
        echo "FAIL: opt_release_safe_control_flow (expected 55, got $opt_rc)"
        FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
    fi
else
    echo "FAIL: opt_release_safe_control_flow (build failed)"
    FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
fi

set +e
"$COMPILER" test -OReleaseSafe tests/test_std_crypto_json.zig
opt_rc=$?
set -e
if [ "$opt_rc" -eq 0 ]; then
    echo "PASS: opt_release_safe_crypto_json"
    PASS_COUNT=`expr "$PASS_COUNT" + 1`
else
    echo "FAIL: opt_release_safe_crypto_json (exit $opt_rc)"
    FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
fi

set +e
"$COMPILER" test -OReleaseFast tests/test_std_math_sort_hash.zig
opt_rc=$?
set -e
if [ "$opt_rc" -eq 0 ]; then
    echo "PASS: opt_release_fast_math_sort_hash"
    PASS_COUNT=`expr "$PASS_COUNT" + 1`
else
    echo "FAIL: opt_release_fast_math_sort_hash (exit $opt_rc)"
    FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
fi

set +e
"$COMPILER" test -OReleaseFast tests/test_std_hashmap_io.zig
opt_rc=$?
set -e
if [ "$opt_rc" -eq 0 ]; then
    echo "PASS: opt_release_fast_hashmap_io"
    PASS_COUNT=`expr "$PASS_COUNT" + 1`
else
    echo "FAIL: opt_release_fast_hashmap_io (exit $opt_rc)"
    FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
fi

# Verify native build.zig build system (install, run, test)
BUILD_PREFIX="$OUT_DIR/zig_out_sample"
if "$COMPILER" build --build-file tests/build_sample/build.zig -Doptimize=ReleaseSafe --prefix "$BUILD_PREFIX" && [ -f "$BUILD_PREFIX/lib/libhello_lib.a" ]; then
    set +e
    "$BUILD_PREFIX/bin/hello_build"
    bs_rc=$?
    set -e
    if [ "$bs_rc" -eq 66 ]; then
        echo "PASS: build_system_install (exit 66 + libhello_lib.a)"
        PASS_COUNT=`expr "$PASS_COUNT" + 1`
    else
        echo "FAIL: build_system_install (expected 66, got $bs_rc)"
        FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
    fi
else
    echo "FAIL: build_system_install (build failed)"
    FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
fi

set +e
"$COMPILER" build run --build-file tests/build_sample/build.zig --prefix "$BUILD_PREFIX"
bs_run_rc=$?
set -e
if [ "$bs_run_rc" -eq 66 ]; then
    echo "PASS: build_system_run (exit 66)"
    PASS_COUNT=`expr "$PASS_COUNT" + 1`
else
    echo "FAIL: build_system_run (expected 66, got $bs_run_rc)"
    FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
fi

if "$COMPILER" build test --build-file tests/build_sample/build.zig --prefix "$BUILD_PREFIX"; then
    echo "PASS: build_system_test"
    PASS_COUNT=`expr "$PASS_COUNT" + 1`
else
    echo "FAIL: build_system_test"
    FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
fi

if "$COMPILER" build-exe -OReleaseSmall -o "$OUT_DIR/issue1_release_small" tests/test_issue1_fixes.zig; then
    set +e
    "$OUT_DIR/issue1_release_small"
    iss_rc=$?
    set -e
    if [ "$iss_rc" -eq 91 ]; then
        echo "PASS: issue1_regression_release_small (exit 91)"
        PASS_COUNT=`expr "$PASS_COUNT" + 1`
    else
        echo "FAIL: issue1_regression_release_small (expected 91, got $iss_rc)"
        FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
    fi
else
    echo "FAIL: issue1_regression_release_small (build failed)"
    FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
fi

if "$COMPILER" build-exe -OReleaseFast -o "$OUT_DIR/ppc604e_opt_fast" tests/test_ppc604e_opt.zig; then
    set +e
    "$OUT_DIR/ppc604e_opt_fast"
    p604_rc=$?
    set -e
    if [ "$p604_rc" -eq 99 ]; then
        echo "PASS: ppc604e_opt_release_fast (exit 99)"
        PASS_COUNT=`expr "$PASS_COUNT" + 1`
    else
        echo "FAIL: ppc604e_opt_release_fast (expected 99, got $p604_rc)"
        FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
    fi
else
    echo "FAIL: ppc604e_opt_release_fast (build failed)"
    FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
fi

if "$COMPILER" build-exe -OReleaseSafe -o "$OUT_DIR/ppc604e_opt_safe" tests/test_ppc604e_opt.zig; then
    set +e
    "$OUT_DIR/ppc604e_opt_safe"
    p604s_rc=$?
    set -e
    if [ "$p604s_rc" -eq 99 ]; then
        echo "PASS: ppc604e_opt_release_safe (exit 99)"
        PASS_COUNT=`expr "$PASS_COUNT" + 1`
    else
        echo "FAIL: ppc604e_opt_release_safe (expected 99, got $p604s_rc)"
        FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
    fi
else
    echo "FAIL: ppc604e_opt_release_safe (build failed)"
    FAIL_COUNT=`expr "$FAIL_COUNT" + 1`
fi

echo "Verification summary: $PASS_COUNT passed, $FAIL_COUNT failed"
if [ "$FAIL_COUNT" -ne 0 ]; then
    exit 1
fi
