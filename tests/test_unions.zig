const Value = union(enum) {
    integer: i32,
    floating: f64,
    none,
};

const RawWord = extern union {
    as_i32: i32,
    as_u32: u32,
};

fn evaluate(v: *Value) i32 {
    return switch (v.*) {
        .integer => |n| n * 2,
        .floating => |f| @intFromFloat(f),
        .none => 7,
    };
}

pub fn main() i32 {
    var v1: Value = Value{ .integer = 15 };
    var v2: Value = Value{ .floating = 12.9 };
    var v3: Value = Value{ .none = undefined };

    var rw: RawWord = RawWord{ .as_i32 = 11 };
    const raw_out: i32 = @intCast(rw.as_u32); // 11

    return evaluate(&v1) + evaluate(&v2) + evaluate(&v3) + raw_out; // 30 + 12 + 7 + 11 = 60
}
