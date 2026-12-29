pub fn main() i32 {
    const a: f16 = 1.5;
    const b: f16 = 2.5;
    const sum: f16 = a + b; // 4.0
    const prod: f16 = sum * 3.0; // 12.0
    var arr: [2]f16 = [2]f16{ 10.0, 20.0 };
    const total: f16 = prod + arr[0] + arr[1]; // 42.0
    const sz: i32 = @sizeOf(f16); // 2
    const iv: i32 = @intFromFloat(total); // 42
    return iv + sz; // 44
}
