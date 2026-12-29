#!/bin/sh
# Build the AIX 4.3 Zig 0.17.1 compiler in strict C89 debug mode.
# Uses a single translation unit for sub-20-second xlc compile times on AIX 4.3.
# Default compiler is IBM XL C (xlc); override with CC=gcc or CC=clang.
set -eu

CC="${CC:-xlc}"
CFLAGS="${CFLAGS:--g}"
OUTPUT="${OUTPUT:-build/zig_compiler}"

mkdir -p build

case "$CC" in
    xlc|xlc_r|cc)
        STD_FLAGS="-qlanglvl=ansi"
        ;;
    *)
        STD_FLAGS="-std=c89 -pedantic -Wall -Wextra"
        ;;
esac

echo "Compiling zig_compiler with $CC $STD_FLAGS $CFLAGS ..."
"$CC" $STD_FLAGS $CFLAGS -Isrc src/compiler_unity.c -o "$OUTPUT"

echo "Build complete: $OUTPUT"
