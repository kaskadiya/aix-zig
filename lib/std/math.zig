// Mathematical constants, integer math, and IEEE-754 floating-point utilities for AIX 4.3.

pub const pi: f64 = 3.14159265358979323846;
pub const tau: f64 = 6.28318530717958647692;
pub const e: f64 = 2.71828182845904523536;
pub const ln2: f64 = 0.69314718055994530942;
pub const sqrt2: f64 = 1.41421356237309504880;

pub const max_u8: u8 = 255;
pub const max_u16: u16 = 65535;
pub const max_u32: u32 = 4294967295;
pub const max_i32: i32 = 2147483647;

pub fn clamp(comptime T: type, value: T, lower: T, upper: T) T {
    if (value < lower) {
        return lower;
    }
    if (value > upper) {
        return upper;
    }
    return value;
}

pub fn absI32(x: i32) i32 {
    if (x < 0) {
        return -x;
    }
    return x;
}

pub fn absI64(x: i64) i64 {
    if (x < 0) {
        return -x;
    }
    return x;
}

pub fn gcd(a_in: u32, b_in: u32) u32 {
    var a: u32 = a_in;
    var b: u32 = b_in;
    while (b != 0) {
        const r: u32 = a % b;
        a = b;
        b = r;
    }
    return a;
}

pub fn lcm(a: u32, b: u32) u32 {
    if (a == 0 or b == 0) {
        return 0;
    }
    return (a / gcd(a, b)) * b;
}

pub fn powU32(base_in: u32, exp_in: u32) u32 {
    var result: u32 = 1;
    var base: u32 = base_in;
    var exp: u32 = exp_in;
    while (exp > 0) {
        if ((exp & 1) != 0) {
            result = result * base;
        }
        base = base * base;
        exp = exp >> 1;
    }
    return result;
}

pub fn isPowerOfTwo(x: u32) bool {
    return x != 0 and (x & (x - 1)) == 0;
}

pub fn ceilPowerOfTwo(x: u32) u32 {
    if (x <= 1) {
        return 1;
    }
    var v: u32 = x - 1;
    v = v | (v >> 1);
    v = v | (v >> 2);
    v = v | (v >> 4);
    v = v | (v >> 8);
    v = v | (v >> 16);
    return v + 1;
}

pub fn log2U32(x: u32) u32 {
    if (x == 0) {
        return 0;
    }
    return 31 - @clz(x);
}

pub fn rotl32(x: u32, r: u5) u32 {
    if (r == 0) {
        return x;
    }
    const shift_r: u5 = @intCast(32 - @as(u32, @intCast(r)));
    return (x << r) | (x >> shift_r);
}

pub fn rotr32(x: u32, r: u5) u32 {
    if (r == 0) {
        return x;
    }
    const shift_l: u5 = @intCast(32 - @as(u32, @intCast(r)));
    return (x >> r) | (x << shift_l);
}

pub fn fabs(x: f64) f64 {
    return @abs(x);
}

pub fn trunc(x: f64) f64 {
    const iv: i32 = @intFromFloat(x);
    return @floatFromInt(iv);
}

pub fn floor(x: f64) f64 {
    const t: f64 = trunc(x);
    if (x < t) {
        return t - 1.0;
    }
    return t;
}

pub fn ceil(x: f64) f64 {
    const t: f64 = trunc(x);
    if (x > t) {
        return t + 1.0;
    }
    return t;
}

pub fn round(x: f64) f64 {
    if (x >= 0.0) {
        return floor(x + 0.5);
    }
    return ceil(x - 0.5);
}

pub fn sqrt(x: f64) f64 {
    if (x <= 0.0) {
        return 0.0;
    }
    var guess: f64 = if (x > 1.0) x * 0.5 else 1.0;
    var i: u32 = 0;
    while (i < 24) {
        guess = 0.5 * (guess + x / guess);
        i += 1;
    }
    return guess;
}

pub fn powi(base: f64, exp: i32) f64 {
    var e_abs: u32 = if (exp < 0) @intCast(-exp) else @intCast(exp);
    var acc: f64 = 1.0;
    var b: f64 = base;
    while (e_abs > 0) {
        if ((e_abs & 1) != 0) {
            acc = acc * b;
        }
        b = b * b;
        e_abs = e_abs >> 1;
    }
    if (exp < 0) {
        return 1.0 / acc;
    }
    return acc;
}

pub fn sin(x_in: f64) f64 {
    var x: f64 = x_in;
    while (x > pi) {
        x = x - tau;
    }
    while (x < -pi) {
        x = x + tau;
    }
    const x2: f64 = x * x;
    var term: f64 = x;
    var sum: f64 = x;
    var n: i32 = 1;
    while (n <= 9) {
        const d1: f64 = @floatFromInt(2 * n);
        const d2: f64 = @floatFromInt(2 * n + 1);
        term = -term * x2 / (d1 * d2);
        sum = sum + term;
        n += 1;
    }
    return sum;
}

pub fn cos(x_in: f64) f64 {
    return sin(x_in + pi * 0.5);
}

pub fn exp(x: f64) f64 {
    var term: f64 = 1.0;
    var sum: f64 = 1.0;
    var n: i32 = 1;
    while (n <= 24) {
        const nf: f64 = @floatFromInt(n);
        term = term * x / nf;
        sum = sum + term;
        n += 1;
    }
    return sum;
}

pub fn approxEqAbs(a: f64, b: f64, tolerance: f64) bool {
    return fabs(a - b) <= tolerance;
}
