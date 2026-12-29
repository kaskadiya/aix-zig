const Triple = struct { i32, f64, bool };

pub fn main() i32 {
    const t: Triple = .{ 14, 6.5, true };
    const anon = .{ 3, 7, 11 };

    var total: i32 = t[0] + @intFromFloat(t[1]); // 14 + 6 = 20
    if (t[2]) {
        total += 5; // 25
    }
    total += anon[0] + anon[1] + anon[2]; // +21 -> 46
    return total;
}
