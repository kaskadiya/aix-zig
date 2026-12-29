// Test extended-precision software floating-point types: f80 and f128.

const g80: f80 = 2.5;
const g128: f128 = 3.5;

const ExtPair = struct {
    a: f80,
    b: f128,
};

fn addF80(x: f80, y: f80) f80 {
    return x + y;
}

fn mulF128(x: f128, y: f128) f128 {
    return x * y;
}

pub fn main() i32 {
    if (@sizeOf(f80) != 16) return 1;
    if (@bitSizeOf(f80) != 80) return 2;
    if (@sizeOf(f128) != 16) return 3;
    if (@bitSizeOf(f128) != 128) return 4;

    // Verify exact big-endian IEEE-754 binary128 bit patterns
    const one128: f128 = 1.0;
    const p128: *const u32 = @ptrCast(&one128);
    if (p128.* != 0x3FFF0000) return 5;

    const three_half_128: f128 = g128;
    const p35: *const u32 = @ptrCast(&three_half_128);
    if (p35.* != 0x4000C000) return 6;

    // Verify exact big-endian 80-bit extended bit pattern for 1.0 (exp=0x3FFF, int_bit=1)
    const one80: f80 = 1.0;
    const p80: *const u32 = @ptrCast(&one80);
    if (p80.* != 0x3FFF8000) return 7;

    // Arithmetic and function calls on f80 and f128
    const s80: f80 = addF80(g80, 1.5); // 4.0
    const m128: f128 = mulF128(g128, 2.0); // 7.0
    const neg128: f128 = -m128;
    if (!(neg128 < 0.0)) return 8;
    if (!(s80 == 4.0)) return 9;

    // Struct and array storage
    var pair: ExtPair = ExtPair{ .a = s80, .b = m128 };
    pair.a = pair.a + 2.0; // 6.0
    pair.b = pair.b / 2.0; // 3.5

    var arr: [2]f128 = .{ 10.0, 20.5 };
    const arr_sum: f128 = arr[0] + arr[1]; // 30.5

    // Casts between f80, f128, f64, i32
    const i_a: i32 = @intFromFloat(pair.a);       // 6
    const i_b: i32 = @intFromFloat(pair.b * 2.0); // 7
    const i_c: i32 = @intFromFloat(arr_sum * 2.0); // 61
    const f_from_i: f128 = @floatFromInt(i_a - 8); // -2.0
    const i_d: i32 = @intFromFloat(f_from_i);      // -2

    // 6 + 7 + 61 - 2 = 72
    return i_a + i_b + i_c + i_d;
}
