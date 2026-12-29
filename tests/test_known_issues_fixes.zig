const std = @import("std");

const CombinedErr = std.posix.PosixError || std.heap.AllocError || error{
    CustomFail,
};

const Vec3 = struct {
    x: i32,
    y: i32,
    z: i32,
};

const Box4 = struct {
    a: i32,
    b: i32,
    c: i32,
    d: i32,
};

fn sumVec3ByValue(v: Vec3, scale: i32) i32 {
    return (v.x + v.y + v.z) * scale;
}

fn sumBox4ByValue(b: Box4) i32 {
    return b.a + b.b + b.c + b.d;
}

fn maybeErr(flag: bool) CombinedErr!i32 {
    if (!flag) {
        return error.CustomFail;
    }
    return 15;
}

fn largeStackFrameSum() i32 {
    var huge: [40000]u8 = undefined;
    var tail_local: i32 = 12;
    huge[0] = 5;
    huge[20000] = 7;
    huge[39999] = 9;
    return @as(i32, @intCast(huge[0])) + @as(i32, @intCast(huge[20000])) +
           @as(i32, @intCast(huge[39999])) + tail_local;
}

pub fn main() i32 {
    // 1. Multi-word struct parameters passed by value (12 bytes and 16 bytes)
    const v: Vec3 = Vec3{ .x = 2, .y = 3, .z = 5 };
    const s1: i32 = sumVec3ByValue(v, 2); // 20
    const s2: i32 = sumBox4ByValue(Box4{ .a = 1, .b = 2, .c = 3, .d = 4 }); // 10

    // 2. Capture if expressions (optional and error union)
    const opt_some: ?i32 = 8;
    const opt_none: ?i32 = null;
    const c1: i32 = if (opt_some) |val| val + 2 else 0; // 10
    const c2: i32 = if (opt_none) |val| val else 4; // 4
    const c3: i32 = if (maybeErr(true)) |val| val else |_| 0; // 15
    const c4: i32 = if (maybeErr(false)) |_| 0 else |e| if (e == error.CustomFail) 6 else 0; // 6

    // 3. Large stack frame (>32 KiB)
    const big_sum: i32 = largeStackFrameSum(); // 5 + 7 + 9 + 12 = 33

    // Total: 20 + 10 + 10 + 4 + 15 + 6 + 33 = 98
    return s1 + s2 + c1 + c2 + c3 + c4 + big_sum;
}
