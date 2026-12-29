fn add_pair(a: i32, b: i32) i32 {
    return a + b;
}

fn mul_pair(a: i32, b: i32) i32 {
    return a * b;
}

fn apply(op: *const fn (i32, i32) i32, x: i32, y: i32) i32 {
    return op(x, y);
}

fn sum_ten(a1: i32, a2: i32, a3: i32, a4: i32, a5: i32,
           a6: i32, a7: i32, a8: i32, a9: i32, a10: i32) i32 {
    return a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8 + a9 + a10;
}

pub fn main() i32 {
    const f1: *const fn (i32, i32) i32 = add_pair;
    const f2: *const fn (i32, i32) i32 = &mul_pair;
    const r1: i32 = apply(f1, 6, 4);    // 10
    const r2: i32 = apply(f2, 3, 5);    // 15
    const r3: i32 = sum_ten(1, 2, 3, 4, 5, 6, 7, 8, 9, 10); // 55
    return r1 + r2 + r3; // 80
}
