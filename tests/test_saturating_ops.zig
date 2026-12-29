pub fn main() i32 {
    var a: u8 = 200;
    var b: u8 = 100;
    const sum_sat: u8 = a +| b; // 255

    var c: u8 = 10;
    var d: u8 = 25;
    const sub_sat: u8 = c -| d; // 0

    var m1: u8 = 20;
    var m2: u8 = 20;
    const mul_sat: u8 = m1 *| m2; // 255

    var s1: i8 = 100;
    var s2: i8 = 50;
    const sadd_sat: i8 = s1 +| s2; // 127

    const res: i32 = (@as(i32, sum_sat) - 200) + @as(i32, sub_sat) + (@as(i32, mul_sat) - 250) + (@as(i32, sadd_sat) - 100);
    // 55 + 0 + 5 + 27 = 87
    return res;
}
