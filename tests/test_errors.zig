const MathError = error{
    DivisionByZero,
    NegativeInput,
};

var cleanup_counter: i32 = 0;

fn safe_div(a: i32, b: i32) MathError!i32 {
    errdefer cleanup_counter += 10;
    if (b == 0) {
        return error.DivisionByZero;
    }
    return a / b;
}

fn compute(a: i32, b: i32) !i32 {
    const q: i32 = try safe_div(a, b);
    return q + 5;
}

pub fn main() i32 {
    const ok_val: i32 = compute(40, 4) catch 0;    // 10 + 5 = 15, cleanup_counter stays 0
    const err_val: i32 = compute(40, 0) catch 7;   // error -> cleanup_counter += 10, returns 7
    return ok_val + err_val + cleanup_counter;     // 15 + 7 + 10 = 32
}
