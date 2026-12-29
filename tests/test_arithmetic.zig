fn add(a: i32, b: i32) i32 {
    return a + b;
}

fn multiply_and_subtract(x: i32, y: i32, z: i32) i32 {
    return (x * y) - z;
}

pub fn main() i32 {
    const a: i32 = add(10, 12);
    const b: i32 = multiply_and_subtract(5, 6, 10);
    return a + b;
}
