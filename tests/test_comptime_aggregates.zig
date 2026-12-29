// Test comptime evaluation of pointers, slices, strings, arrays, and structs.

const Point = struct {
    x: i32,
    y: i32,
};

fn bumpPtr(p: *i32, delta: i32) void {
    p.* += delta;
}

fn shiftPoint(pt: *Point, dx: i32, dy: i32) void {
    pt.x += dx;
    pt.y += dy;
}

fn makePoint(base_x: i32, base_y: i32) Point {
    var pt: Point = Point{ .x = base_x, .y = base_y };
    shiftPoint(&pt, 3, 7);
    return pt;
}

fn makeSquares() [4]i32 {
    var arr: [4]i32 = .{ 1, 2, 3, 4 };
    for (arr[0..4]) |*elem| {
        elem.* = elem.* * elem.*;
    }
    return arr;
}

fn sumSlice(s: []const i32) i32 {
    var total: i32 = 0;
    for (s) |v| {
        total += v;
    }
    return total;
}

fn testPointersAndSlices() i32 {
    var v: i32 = 10;
    bumpPtr(&v, 5); // 15

    var nums: [4]i32 = .{ 2, 4, 6, 8 };
    const mid: []i32 = nums[1..3]; // {4, 6}
    mid[0] = 10;                   // nums is now {2, 10, 6, 8}
    const mid_sum: i32 = sumSlice(mid); // 16
    return v + mid_sum + nums[1];  // 15 + 16 + 10 = 41
}

fn sliceSuffix(s: []const u8) []const u8 {
    return s[6..9];
}

fn sumBytes(s: []const u8) i32 {
    var total: i32 = 0;
    var i: usize = 0;
    while (i < s.len) {
        total += s[i];
        i += 1;
    }
    return total;
}

pub fn main() i32 {
    const pt: Point = comptime makePoint(4, 5); // x=7, y=12
    const sq: [4]i32 = comptime makeSquares();  // {1, 4, 9, 16} -> sum=30
    const ps: i32 = comptime testPointersAndSlices(); // 41
    const suf: []const u8 = comptime sliceSuffix("hello_aix"); // "aix"
    const bsum: i32 = comptime sumBytes("AB"); // 65 + 66 = 131

    if (pt.x != 7 or pt.y != 12) return 1;
    if (sq[0] != 1 or sq[1] != 4 or sq[2] != 9 or sq[3] != 16) return 2;
    if (ps != 41) return 3;
    if (suf.len != 3 or suf[0] != 'a' or suf[1] != 'i' or suf[2] != 'x') return 4;
    if (bsum != 131) return 5;

    // 7 + 12 + 1 + 4 + 9 + 16 + 41 - 6 = 84
    return pt.x + pt.y + sq[0] + sq[1] + sq[2] + sq[3] + ps - 6;
}
