const Point = struct {
    x: i32,
    y: i32,
};

fn increment_point(p: *Point, dx: i32, dy: i32) void {
    p.x += dx;
    p.y += dy;
}

pub fn main() i32 {
    var pt: Point = Point{ .x = 10, .y = 5 };
    increment_point(&pt, 7, 8);
    return pt.x + pt.y;
}
