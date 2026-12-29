const math = @import("math_module.zig");

pub fn main() i32 {
    var v: math.Vec2 = math.Vec2{ .x = 4, .y = 5 };
    const d: i32 = v.dot(2, 3); // 8 + 15 = 23
    const t: i32 = math.triple_add(2, 5); // 21
    return d + t + math.SCALE_FACTOR; // 23 + 21 + 3 = 47
}
