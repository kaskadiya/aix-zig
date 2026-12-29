const Layout = struct {
    tag: u8,
    value: i32,
};

pub fn main() i32 {
    comptime {
        if (@offsetOf(Layout, "value") != 4) @compileError("expected offset 4");
        if (@bitSizeOf(u7) != 7) @compileError("expected 7 bits");
    }

    const v: u32 = 0x0010_0000;
    const lz: i32 = @intCast(@clz(v));       // 11
    const tz: i32 = @intCast(@ctz(v));       // 20
    const pc: i32 = @intCast(@popCount(@as(u32, 0x0F0F))); // 8

    const sw16: u16 = @byteSwap(@as(u16, 0x0102)); // 0x0201 = 513
    const sw_ok: i32 = if (sw16 == 0x0201) 5 else 0;

    const abs_i: i32 = @abs(@as(i32, -9));   // 9
    const abs_f: i32 = @intFromFloat(@abs(@as(f64, -4.2))); // 4
    const mn: i32 = @min(@as(i32, 12), @as(i32, 6)); // 6
    const mx: i32 = @max(@as(i32, 3), @as(i32, 7));  // 7
    const sh: i32 = @shlExact(@as(i32, 3), @as(u5, 2)); // 12

    const tname: []const u8 = @typeName(i32); // "i32", len 3
    const tlen: i32 = @intCast(tname.len); // 3

    return lz + tz + pc + sw_ok + abs_i + abs_f + mn + mx + sh + tlen;
    // 11 + 20 + 8 + 5 + 9 + 4 + 6 + 7 + 12 + 3 = 85
}
