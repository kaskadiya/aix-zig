const Mode = enum {
    alpha,
    beta,
    gamma,
};

fn classify(x: i32) i32 {
    return switch (x) {
        1, 2 => 10,
        10...20 => 25,
        else => 3,
    };
}

pub fn main() i32 {
    var total: i32 = 0;
    const m: Mode = Mode.beta;

    total += classify(2);   // 10
    total += classify(15);  // 25
    total += classify(99);  // 3

    switch (m) {
        .alpha => { total += 1; },
        .beta => { total += 7; },
        .gamma => { total += 9; },
    }
    return total; // 10 + 25 + 3 + 7 = 45
}
