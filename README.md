# aix-zig

A native Zig 0.17.1 compiler (`zig_compiler`) and standard library (`lib/std`) for IBM AIX 4.3 on 32-bit big-endian PowerPC 604.

The compiler is written in strict ANSI C89 so it builds directly on AIX 4.3 with IBM XL C (`xlc -qlanglvl=ansi -g`). It emits AIX 32-bit PowerPC assembly (`.s`) and invokes the native AIX toolchain (`as -mppc`, `ar`, and `ld /lib/crt0.o ... -lc`) to produce XCOFF executables, object files, and static archives.

## Building

On AIX 4.3 with IBM XL C:

```sh
sh scripts/build_compiler.sh
```

For per-file timestamp-cached builds:

```sh
sh scripts/build_compiler.sh --incremental
```

On another host with GCC (for syntax/codegen testing only; linking requires AIX `as`/`ld`):

```sh
CC=gcc sh scripts/build_compiler.sh
```

## Usage

```sh
build/zig_compiler build-exe -o hello hello.zig
build/zig_compiler build-obj -o hello.o hello.zig
build/zig_compiler build-lib -o libhello.a hello.zig
build/zig_compiler run hello.zig
build/zig_compiler test my_tests.zig
build/zig_compiler -S -o hello.s hello.zig
build/zig_compiler version
```

Common options:

- `-o <path>`: Output file path.
- `-O <mode>`: Optimization mode: `Debug` (default), `ReleaseSafe`, `ReleaseFast`, `ReleaseSmall` (also `-O0`, `-O1`, `-O2`, `-ODebug`, `-OReleaseSafe`, `-OReleaseFast`, `-OReleaseSmall`).
- `-S`: Emit AIX PowerPC assembly only.
- `-c`: Assemble XCOFF `.o` only (equivalent to `build-obj`).
- `--test`: Compile `test "..."` blocks into a test runner binary.
- `-L<dir>` / `-l<name>`: Pass library search directories and libraries to AIX `ld`.
- `--zig-lib-dir <dir>`: Set the directory used to resolve `@import("std")` (also read from `ZIG_LIB_DIR`, or searched in `lib/std.zig`, `../lib/std.zig`, and `/usr/local/lib/zig/std.zig`).

## Verification

Run the 51-test suite natively on AIX 4.3:

```sh
sh scripts/verify_compiler.sh
```

## Currently Supported

### Compiler and Language (Zig 0.17.1)

- **Types**: `void`, `noreturn`, `bool`, arbitrary bit-width integers (`u1`..`u64`, `i1`..`i64`, `usize`, `isize`, `c_int`, `c_char`, `c_short`, `c_long`), `i128`/`u128`, IEEE-754 `f32`/`f64`, single/many/C/volatile/aligned pointers (`*T`, `[*]T`, `[*:0]T`, `align(N)`, `volatile`), slices (`[]T`, `[:0]T`), fixed arrays (`[N]T`), tuples, `struct` (`extern`, `packed`, methods, `const Self = @This()`), `enum`, bare/`extern`/tagged `union(enum)`, `opaque`, optionals (`?T`, including 3-word `?[]T`/`?i64`/`?u64`), error sets and error unions (`!T`, including 3-word `![]T`/`!i64`/`!u64`), function pointers, and `@Vector(N, T)`.
- **Control flow**: `if`/`else`, `while` (with continue expressions and optional captures), `for` (ranges, arrays, slices, index and pointer captures), `switch` (expression and statement, multi-case, `a...b` ranges, tagged union payload captures, `else`), labeled blocks and loops (`blk: { break :blk v; }`), `defer`, `errdefer`, `try`, `catch`, `orelse`, `.?`, and `unreachable`.
- **Arithmetic and operators**: Standard arithmetic, wrapping (`+%`, `-%`, `*%`, `<<%`), saturating (`+|`, `-|`, `*|`, `<<|`), bitwise and shift operators, multiline string literals (`\\...`), compile-time `++` string concatenation, and `@"..."` escaped identifiers.
- **Comptime and generics**: Generic functions and generic type constructors (`comptime T: type`, `anytype`), cached monomorphization, `comptime` blocks and `comptime var`, bounded `comptime` AST interpreter, `inline for`, `inline while`, and compile-time `if` branch pruning.
- **Builtins**: `@import` (multi-file relative paths and `@import("std")`), `@embedFile`, `@This`, `@TypeOf`, `@typeInfo`, `@Type`, `@typeName`, `@field`, `@hasDecl` (`pub`-only per 0.17), `@hasField`, `@sizeOf`, `@alignOf`, `@bitSizeOf`, `@offsetOf`, `@compileError`, `@splat`, `@reduce`, `@Vector`, `@as`, `@intCast`, `@truncate`, `@bitCast`, `@ptrCast`, `@alignCast`, `@intFromPtr`, `@ptrFromInt`, `@floatFromInt`, `@intFromFloat`, `@backingInt`, `@fromBackingInt`, `@divTrunc`, `@divFloor`, `@divCeil`, `@divExact`, `@mod`, `@rem`, `@shlExact`, `@shrExact`, `@clz`, `@ctz`, `@popCount`, `@byteSwap`, `@abs`, `@min`, `@max`.
- **AIX 4.3 / PowerPC 604**: Inline PowerPC `asm [volatile] (...)` with `%[name]` register substitution, C ABI interop (`extern "c"`, `export`), AIX XCOFF function descriptors (`[DS]` / TOC), `sret` by-value struct/union/array returns, stack arguments past 8 registers, debug runtime safety traps (`tw 31, 0, 0`), and a multi-pass PowerPC 604 peephole optimizer (`-OReleaseSafe` / `-OReleaseFast` / `-OReleaseSmall`, folding temp-stack spills, compound local assignments, immediate ALU/shift/multiply strength reductions, and comparison/branch sequences).
- **Zig 0.17.1 removals enforced**: Rejects `i0`, `void{}`, `**`, `errdefer |err|`, `@intFromEnum`, `@enumFromInt`, `@cImport`, and pointers inside `packed struct`.
- **Diagnostics**: Reports `file:line:col` with the offending source line and caret (`^`).

### Standard Library (`lib/std`)

All modules are written in Zig 0.17.1 and re-exported from `lib/std.zig`:

- `std.posix`: AIX 4.3 `<fcntl.h>`/`<unistd.h>` flags and wrappers for `open`, `close`, `read`, `write`, `writeAll`, `lseek`, `unlink`, `mkdir`, `rmdir`, `chdir`, `access`, `dup`, `getpid`, `getppid`, `getuid`, `getenv`, `_exit`.
- `std.fs`: `File` (`read`, `write`, `writeAll`, `seekTo`, `seekFromEnd`, `readToEndAlloc`, `close`), `createFile`, `openFileRead`, `openFileReadWrite`, `deleteFile`, `makeDir`, `deleteDir`, `fileExists`.
- `std.fmt`: `formatUintBuf`, `formatIntBuf` (bases 2–16), `parseUint64`, `parseInt64`, `BufWriter`.
- `std.heap`: `cAllocBytes`/`cFreeBytes`, `FixedBufferAllocator`, `ArenaAllocator`, `alignForward`.
- `std.mem`: `eql`, `set`, `copyForwards`, `copyBackwards`, `startsWith`, `endsWith`, `indexOfScalar`, `lastIndexOfScalar`, `indexOf`, `trimLeft`, `trimRight`, `trim`, `span`, `SplitIterator`, big/little-endian `u16`/`u32` read/write helpers.
- `std.array_list`: Generic `ArrayList(T)`.
- `std.hash_map`: Generic `StringHashMap(V)` and `IntHashMap(K, V)` with open addressing, tombstones, and rehashing.
- `std.io`: `BufferedWriter`, `BufferedReader` (`readByte`, `readUntilDelimiter`), `FixedBufferStream`.
- `std.math`: Constants (`pi`, `tau`, `e`, `ln2`, `sqrt2`), integer math (`clamp`, `gcd`, `lcm`, `powU32`, `isPowerOfTwo`, `ceilPowerOfTwo`, `log2U32`, `rotl32`, `rotr32`), and `f64` math (`fabs`, `trunc`, `floor`, `ceil`, `round`, `sqrt`, `powi`, `sin`, `cos`, `exp`, `approxEqAbs`).
- `std.sort`: `heapSort`, `insertionSort`, `isSorted`, `reverse`, `binarySearch`, `lowerBound`, `upperBound`.
- `std.hash`: `fnv1a32`, `djb2`, `adler32`, IEEE 802.3 `crc32`, `hashU32`.
- `std.time`: `TimeVal`, `timestamp`, `milliTimestamp`, `microTimestamp`, `sleepSeconds`, `sleepMicros`, `Timer`.
- `std.process`: `currentWorkingDir`, `getEnvSlice`, `forkProcess`, `waitPidExitCode`, `runShellCommand`, `exit`.
- `std.net`: AIX 4.3 BSD 4.4 `SockAddrIn`, `Ip4Address`, `TcpListener`, `TcpStream`.
- `std.crypto`: Streaming/one-shot SHA-256, HMAC-SHA256, Xorshift32 `Prng`, `timingSafeEql`.
- `std.json`: `Scanner`, `findObjectFieldRaw`, `parseIntField`, `parseBoolField`, `JsonWriter`.

## Unsupported

- `build.zig` build system and package manager.
- Global graph-coloring register allocator and SSA mid-end IR (optimization is currently a multi-pass PowerPC 604 peephole optimizer plus safety-check stripping in `ReleaseFast`/`ReleaseSmall`).
- Software floating-point types (`f16`, `f80`, `f128`).
- 128-bit integer multiplication and division (`i128`/`u128` currently support addition, subtraction, bitwise operations, and casts).
- `async`/`await`/`anyframe` coroutines.
- Arbitrary comptime evaluation of pointers, slices, or complex aggregates.
- C header translation (`@cImport` was removed in Zig 0.17; declare C symbols with `extern "c"`).
- Cross-compilation to architectures or operating systems other than 32-bit PowerPC AIX 4.3.

## Known Issues

- **Struct parameters larger than 4 bytes**: Passing a struct larger than 4 bytes by value as a function argument only copies the first 4-byte word. Pass larger structs by pointer (`*const T` or `*T`). Returning structs by value works via hidden `sret` pointer.
- **Capture `if` expressions**: `if (opt) |v| ... else ...` and `if (err_union) |v| ... else |_| ...` are supported as statements, not as inline expressions. Use `orelse` or `catch` in expressions.
- **Module-qualified error-set merges**: `const E = A || B;` requires the left operand to be an unqualified identifier or `error{...}`, not a module-qualified name such as `posix.PosixError || heap.AllocError`.
- **Large stack frames**: Functions whose combined locals and temporaries exceed 32 KiB can exceed PowerPC 16-bit signed displacement limits.
- **Incremental build header tracking**: `scripts/build_compiler.sh --incremental` checks `.c` timestamps against `.o` files but does not check `.h` timestamps. Run a full build after modifying header files.
- **QEMU AIX 4.3 boot timing**: Under `qemu-system-ppc-aix -snapshot`, AIX 4.3 occasionally hits a console `getty` respawn stall during boot. Re-booting the snapshot resolves it without modifying the disk image.
