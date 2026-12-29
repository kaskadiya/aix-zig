const Vec3 = struct {
    x: i32,
    y: i32,
    z: i32,

    pub fn init(a: i32, b: i32, c: i32) Vec3 {
        return Vec3{ .x = a, .y = b, .z = c };
    }
};

fn add_vecs(a: *Vec3, b: *Vec3) Vec3 {
    return Vec3{
        .x = a.x + b.x,
        .y = a.y + b.y,
        .z = a.z + b.z,
    };
}

pub fn main() i32 {
    var v1: Vec3 = Vec3.init(5, 10, 15);
    var v2: Vec3 = Vec3.init(1, 2, 3);
    const v3: Vec3 = add_vecs(&v1, &v2);
    return v3.x + v3.y + v3.z; // 6 + 12 + 18 = 36
}
