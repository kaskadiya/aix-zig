fn find_even(x: i32) ?i32 {
    if (x % 2 == 0) {
        return x;
    }
    return null;
}

pub fn main() i32 {
    var acc: i32 = 0;

    const a: ?i32 = find_even(10);
    const b: ?i32 = find_even(7);

    acc += a orelse 1; // 10
    acc += b orelse 9; // 9 -> 19

    if (a) |v| {
        acc += v; // +10 -> 29
    }
    if (b) |v| {
        acc += v; // skipped
    } else {
        acc += 4; // +4 -> 33
    }

    var target: i32 = 12;
    const p: ?*i32 = &target;
    if (p) |ptr| {
        acc += ptr.*; // +12 -> 45
    }
    const np: ?*i32 = null;
    if (np == null) {
        acc += 5; // +5 -> 50
    }

    return acc; // 50
}
