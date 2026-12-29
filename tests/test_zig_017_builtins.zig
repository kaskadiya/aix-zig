const Status = enum(u8) {
    idle = 3,
    active = 10,
};

pub fn main() i32 {
    const s: Status = Status.active;
    const code: i32 = @intCast(@backingInt(s));
    const ceil_val: i32 = @divCeil(@as(i32, 20), @as(i32, 3));
    return code + ceil_val;
}
