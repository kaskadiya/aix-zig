fn combine_f64(a: f64, b: f64) f64 {
    return (a * b) + 2.5;
}

fn add_f32(a: f32, b: f32) f32 {
    return a + b;
}

pub fn main() i32 {
    const x: f64 = @floatFromInt(@as(i32, 6));
    const y: f64 = 3.5;
    const r: f64 = combine_f64(x, y); // 6.0 * 3.5 + 2.5 = 23.5
    const s: f32 = add_f32(10.25, 4.75); // 15.0
    var cmp_bonus: i32 = 0;
    if (r > 23.0 and r < 24.0) {
        cmp_bonus = 2;
    }
    const ri: i32 = @intFromFloat(r); // 23
    const si: i32 = @intFromFloat(s); // 15
    return ri + si + cmp_bonus; // 23 + 15 + 2 = 40
}
