// Verification test for PowerPC 604e optimizations:
// callee-saved GPR allocation (r20..r30), FMA (fmadd/fmsub), fsel (@min/@max),
// stfiwx (@intFromFloat), auto-update loops, and unsigned div/rem strength reduction.

fn addOne(x: i32) i32 {
    return x + 1;
}

fn bumpPtr(p: *i32) void {
    p.* += 5;
}

fn hotLoop(n: u32) u32 {
    var i: u32 = 0;
    var acc: u32 = 0;
    while (i < n) {
        acc += i;
        i += 1;
    }
    return acc;
}

fn divRemPow2(x: u32) u32 {
    const q: u32 = x / 8;
    const r: u32 = x % 16;
    return q + r;
}

fn fmaAndSel(a: f64, b: f64, c: f64) i32 {
    const fused_add: f64 = a * b + c; // fmadd: 3.0 * 4.0 + 2.5 = 14.5
    const fused_sub: f64 = a * b - c; // fmsub: 3.0 * 4.0 - 2.5 = 9.5
    const lo: f64 = @min(fused_add, fused_sub); // fsel: 9.5
    const hi: f64 = @max(fused_add, fused_sub); // fsel: 14.5
    const total: f64 = lo + hi;                 // 24.0
    return @intFromFloat(total);                // stfiwx: 24
}

pub fn main() i32 {
    // 1. Register-allocated loop across function calls
    var s: u32 = hotLoop(10); // 45
    var k: i32 = addOne(4);   // 5
    var taken: i32 = 10;
    bumpPtr(&taken);          // 15 (address-taken must stay on stack)

    // 2. Power-of-2 unsigned div/rem (rlwinm / andi.)
    const dr: u32 = divRemPow2(43); // 43/8=5, 43%16=11 -> 16

    // 3. FMA + branchless fsel + stfiwx
    const f_res: i32 = fmaAndSel(3.0, 4.0, 2.5); // 24

    // 4. Auto-update stbu loop via @splat
    var buf: [64]u8 = @splat(3);
    if (buf[0] != 3 or buf[63] != 3) return 1;

    // 45 + 5 + 15 + 16 + 24 - 6 = 99
    return @as(i32, @intCast(s + dr)) + k + taken + f_res - 6;
}
