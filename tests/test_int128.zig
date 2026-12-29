pub fn main() i32 {
    const a: u128 = 1000000000;
    const b: u128 = 2000000000;
    const sum: u128 = a + b;
    const diff: u128 = b - a;
    const mask: u128 = 0xFF;
    const low: u128 = sum & mask;

    // 128-bit multiplication exceeding 64 bits: (10^9 * 2*10^9) = 2*10^18, then * 1000 = 2*10^21
    const prod1: u128 = a * b;
    const k1000: u128 = 1000;
    const prod2: u128 = prod1 * k1000;
    // 128-bit division & remainder back down: prod2 / b = 10^12, then / a = 1000
    const q1: u128 = prod2 / b;
    const q2: u128 = q1 / a; // 1000
    const k97: u128 = 97;
    const rem: u128 = q2 % k97; // 1000 % 97 = 30

    // Signed i128 negative mul/div/rem: (-120 * 3) / 10 = -36; -36 + 48 = 12
    const p120: i128 = 120;
    const zero128: i128 = 0;
    const n120: i128 = zero128 - p120;
    const three: i128 = 3;
    const ten: i128 = 10;
    const sprod: i128 = n120 * three; // -360
    const squot: i128 = sprod / ten;  // -36
    const p48: i128 = 48;
    const sres: i128 = squot + p48;   // 12

    const r1: i32 = @truncate(diff);
    const r2: i32 = @truncate(low);
    const r3: i32 = @truncate(rem);  // 30
    const r4: i32 = @truncate(sres); // 12
    if (r1 == 1000000000 and r2 == 0) {
        return r3 + r4; // 30 + 12 = 42
    }
    return 1;
}
