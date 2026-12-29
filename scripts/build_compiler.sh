#!/bin/sh
# Build the AIX 4.3 Zig 0.17.1 compiler in strict C89 debug mode.
# Default compiler is IBM XL C (xlc); override with CC=gcc or CC=clang.
# Pass --incremental for per-module timestamp-cached object builds.
set -eu

CC="${CC:-xlc}"
CFLAGS="${CFLAGS:--g}"
OUTPUT="${OUTPUT:-build/zig_compiler}"
INCREMENTAL=0

if [ "${1:-}" = "--incremental" ]; then
    INCREMENTAL=1
fi

mkdir -p build

case "$CC" in
    xlc|xlc_r|cc)
        STD_FLAGS="-qlanglvl=ansi"
        ;;
    *)
        STD_FLAGS="-std=c89 -pedantic -Wall -Wextra"
        ;;
esac

if [ "$INCREMENTAL" -eq 1 ]; then
    mkdir -p build/obj
    OBJS=""
    for src in src/memory_arena.c src/diagnostic.c src/lexer.c src/parser.c \
               src/ast_clone.c src/semantic_analyzer.c src/powerpc_emitter.c \
               src/powerpc_optimizer.c src/driver.c; do
        base=`basename "$src" .c`
        obj="build/obj/$base.o"
        need_build=0
        if [ ! -f "$obj" ] || [ "$src" -nt "$obj" ]; then
            need_build=1
        else
            for hdr in src/*.h; do
                if [ "$hdr" -nt "$obj" ]; then
                    need_build=1
                    break
                fi
            done
        fi
        if [ "$need_build" -eq 1 ]; then
            echo "Compiling $src ..."
            "$CC" $STD_FLAGS $CFLAGS -Isrc -c "$src" -o "$obj"
        fi
        OBJS="$OBJS $obj"
    done
    echo "Linking $OUTPUT ..."
    "$CC" $CFLAGS $OBJS -o "$OUTPUT"
else
    echo "Compiling zig_compiler with $CC $STD_FLAGS $CFLAGS ..."
    "$CC" $STD_FLAGS $CFLAGS -Isrc src/compiler_unity.c -o "$OUTPUT"
fi

echo "Build complete: $OUTPUT"
