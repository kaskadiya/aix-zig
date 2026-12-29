pub fn main() i32 {
    asm volatile ("nop");

    const x: i32 = 17;
    const y: i32 = 25;
    const sum: i32 = asm volatile (
        \\add %[ret], %[a], %[b]
        : [ret] "=r" (-> i32),
        : [a] "r" (x),
          [b] "r" (y),
    ); // 42

    // PowerPC cntlzw: count leading zeros of 0x00010000 -> 15
    var lz: i32 = 0;
    const mask: i32 = 0x00010000;
    asm volatile (
        \\cntlzw %[out], %[val]
        : [out] "=r" (lz),
        : [val] "r" (mask),
    );

    return sum + lz; // 42 + 15 = 57
}
