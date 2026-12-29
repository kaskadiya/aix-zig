const Record = struct {
    x: i32,
    y: i32,
    z: u8,
};

fn kind_score(comptime T: type) i32 {
    return switch (@typeInfo(T)) {
        .int => 10,
        .float => 20,
        .@"struct" => 30,
        else => 0,
    };
}

pub fn main() i32 {
    comptime {
        if (@typeInfo(i32) != .int) @compileError("expected int");
        if (@typeInfo(i32).int.bits != 32) @compileError("expected 32 bits");
        if (@typeInfo(f64).float.bits != 64) @compileError("expected 64 bits");
        if (@typeInfo(Record).@"struct".fields.len != 3) @compileError("expected 3 fields");
    }

    var rec: Record = Record{ .x = 8, .y = 4, .z = 2 };
    @field(rec, "y") += 6; // 10
    const sum_fields: i32 = @field(rec, "x") + @field(rec, "y"); // 8 + 10 = 18

    const scores: i32 = kind_score(i32) + kind_score(f64) + kind_score(Record); // 10 + 20 + 30 = 60
    return sum_fields + scores; // 78
}
