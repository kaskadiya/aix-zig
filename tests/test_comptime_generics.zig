fn max_val(comptime T: type, a: T, b: T) T {
    if (a > b) {
        return a;
    }
    return b;
}

fn scale_by(comptime factor: i32, x: i32) i32 {
    return x * factor;
}

fn Pair(comptime T: type) type {
    return struct {
        first: T,
        second: T,
    };
}

const IntPair = Pair(i32);
const LongPair = Pair(i64);

pub fn main() i32 {
    const m1: i32 = max_val(i32, 12, 19); // 19
    const m2: i64 = max_val(i64, 1000000005, 1000000001) - 1000000000; // 5
    const s1: i32 = scale_by(4, 3); // 12

    const p1: IntPair = IntPair{ .first = 7, .second = 8 }; // 15
    const p2: LongPair = LongPair{ .first = 2000000004, .second = 2000000000 };
    const p2_diff: i32 = @intCast(p2.first - p2.second); // 4

    return m1 + @intCast(m2) + s1 + p1.first + p1.second + p2_diff; // 19 + 5 + 12 + 15 + 4 = 55
}
