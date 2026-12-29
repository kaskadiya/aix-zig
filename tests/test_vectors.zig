const Vec4 = @Vector(4, i32);

pub fn main() i32 {
    const a: Vec4 = .{ 1, 2, 3, 4 };
    const b: Vec4 = @splat(5);
    const sum_vec: Vec4 = a + b;  // { 6, 7, 8, 9 }
    const prod_vec: Vec4 = a * b; // { 5, 10, 15, 20 }

    const total: i32 = @reduce(.Add, sum_vec); // 30
    const highest: i32 = @reduce(.Max, prod_vec); // 20
    const lane2: i32 = sum_vec[2]; // 8
    return total + highest + lane2; // 30 + 20 + 8 = 58
}
