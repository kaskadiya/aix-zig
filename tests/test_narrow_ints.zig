pub fn main() i32 {
    const a: u4 = 12;
    const b: u4 = 7;
    const wrapped: u4 = a +% b; // (12 + 7) mod 16 = 3

    const big: u32 = 0x1FF;
    const low7: u7 = @truncate(big); // 127

    const neg_src: i32 = 31; // 5-bit signed = -1
    const s5: i5 = @truncate(neg_src); // -1

    return @as(i32, wrapped) + @as(i32, low7) + @as(i32, s5); // 3 + 127 - 1 = 129
}
