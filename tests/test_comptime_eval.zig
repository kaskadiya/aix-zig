fn fibonacci(n: i32) i32 {
    if (n <= 1) return n;
    return fibonacci(n - 1) + fibonacci(n - 2);
}

fn triangular(n: i32) i32 {
    var acc: i32 = 0;
    var k: i32 = 1;
    while (k <= n) : (k += 1) {
        acc += k;
    }
    return acc;
}

pub fn main() i32 {
    const f8: i32 = comptime fibonacci(8);  // 21
    const t5: i32 = comptime triangular(5); // 15

    var unrolled: i32 = 0;
    comptime var i: i32 = 1;
    inline while (i <= 4) : (i += 1) {
        unrolled += i * 2; // 2 + 4 + 6 + 8 = 20
    }

    return f8 + t5 + unrolled; // 21 + 15 + 20 = 56
}
