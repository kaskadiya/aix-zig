pub fn main() i32 {
    comptime {
        if (@sizeOf(u128) != 16) @compileError("expected 16-byte u128");
        if (@bitSizeOf(i128) != 128) @compileError("expected 128-bit i128");
    }

    const a: u128 = 0x1_0000_0000;
    const b: u128 = 0x1_0000_0020;
    const diff: u128 = b - a; // 32
    const c: u128 = 10;
    const sum: u128 = diff + c; // 42

    const low_val: i32 = @intCast(sum);
    return low_val; // 42
}
