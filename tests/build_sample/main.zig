const std = @import("std");

pub fn computeValue(a: i32, b: i32) i32 {
    return a * 10 + b;
}

pub fn main() i32 {
    var buf: [32]u8 = @splat(0);
    var w: std.fmt.BufWriter = std.fmt.BufWriter.init(buf[0..32]);
    w.writeAll("aix-build") catch return 1;
    if (!std.mem.eql(u8, w.written(), "aix-build")) {
        return 2;
    }
    return computeValue(6, 6);
}

test "build.zig sample unit test" {
    try std.expectEqual(i32, 66, computeValue(6, 6));
    try std.expect(std.mem.eql(u8, "build.zig", "build.zig"));
}
