fn add_i64(a: i64, b: i64) i64 {
    return a + b;
}

pub fn main() i32 {
    const big: u64 = 0x1_0000_0000;
    const shifted: u64 = big >> 28; // 16
    const a: i64 = 5000000000;
    const b: i64 = -4999999970;
    const diff: i64 = add_i64(a, b); // 30
    var bonus: i32 = 0;
    if (a > b and big > 0xFFFF_FFFF) {
        bonus = 4;
    }
    const s_i32: i32 = @intCast(shifted);
    const d_i32: i32 = @intCast(diff);
    return s_i32 + d_i32 + bonus; // 16 + 30 + 4 = 50
}
