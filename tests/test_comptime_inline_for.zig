pub fn main() i32 {
    comptime {
        if (@sizeOf(usize) != 4) {
            @compileError("expected 32-bit AIX usize");
        }
        if (@sizeOf(i64) != 8) {
            @compileError("expected 8-byte i64");
        }
    }

    var acc: i32 = 0;
    inline for (0..5) |i| {
        if (i == 3) {
            acc += 20;
        } else {
            acc += i;
        }
    }
    // 0 + 1 + 2 + 20 + 4 = 27
    return acc;
}
