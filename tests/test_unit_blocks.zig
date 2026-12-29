const std = @import("../lib/std.zig");

test "memory helpers and heap allocation on AIX 4.3" {
    const buf: []u8 = try std.allocBytes(8);
    defer std.freeBytes(buf);

    std.memSet(u8, buf, 42);
    try std.expectEqual(u8, 42, buf[0]);
    try std.expectEqual(u8, 42, buf[7]);

    var expected: [8]u8 = @splat(42);
    const exp_slice: []const u8 = expected[0..8];
    try std.expect(std.memEql(u8, buf, exp_slice));
}

test "copy and stdout output" {
    var src: [4]i32 = [4]i32{ 10, 20, 30, 40 };
    var dst: [4]i32 = @splat(0);
    std.memCopy(i32, dst[0..4], src[0..4]);
    try std.expectEqual(i32, 30, dst[2]);
}
