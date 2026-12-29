pub const SCALE_FACTOR: i32 = 3;

pub const Vec2 = struct {
    x: i32,
    y: i32,

    pub fn dot(self: *Vec2, ox: i32, oy: i32) i32 {
        return self.x * ox + self.y * oy;
    }
};

pub fn triple_add(a: i32, b: i32) i32 {
    return (a + b) * SCALE_FACTOR;
}
