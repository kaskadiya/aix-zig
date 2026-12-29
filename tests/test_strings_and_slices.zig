const std = @import("../lib/std.zig");

pub fn main() i32 {
    const msg: [:0]const u8 = "AIX " ++ "4.3 " ++ "Zig!\n";
    _ = std.writeStdout(msg);

    const multi: []const u8 =
        \\line1
        \\line2
    ;
    // "line1\nline2" has length 11; msg has length 13
    const len_sum: i32 = @intCast(msg.len + multi.len); // 13 + 11 = 24
    return len_sum;
}
