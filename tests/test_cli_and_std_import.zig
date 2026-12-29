const std = @import("std");

pub fn main() i32 {
    var buf: [64]u8 = @splat(0);
    const formatted: []u8 = std.fmt.formatIntBuf(buf[0..64], 77, 10, false) catch return 1;
    const parsed: i64 = std.fmt.parseInt64(formatted, 10) catch return 2;
    return @intCast(parsed);
}
