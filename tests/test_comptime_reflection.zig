fn Box(comptime T: type) type {
    return struct {
        a: T,
        b: T,

        pub fn sum(self: *@This()) T {
            return self.a + self.b;
        }

        fn private_helper() i32 {
            return 1;
        }
    };
}

const IntBox = Box(i32);

fn double_any(val: anytype) @TypeOf(val) {
    return val + val;
}

pub fn main() i32 {
    var total: i32 = 0;

    // @This() inside generic struct method
    var b: IntBox = IntBox{ .a = 11, .b = 9 };
    total += b.sum(); // 20

    // @hasDecl (Zig 0.17.1: true ONLY for pub declarations)
    if (@hasDecl(IntBox, "sum")) {
        total += 5; // 25
    } else {
        @compileError("IntBox.sum must be public");
    }
    if (@hasDecl(IntBox, "private_helper")) {
        @compileError("private_helper must not be visible to @hasDecl in Zig 0.17.1");
    } else {
        total += 5; // 30
    }

    // @hasField
    if (@hasField(IntBox, "a") and !@hasField(IntBox, "nonexistent")) {
        total += 4; // 34
    }

    // @splat (Zig 0.17.1 replacement for **)
    const repeated: [4]i32 = @splat(3);
    for (repeated) |elem| {
        total += elem; // +12 -> 46
    }

    // anytype + @TypeOf
    const d1: i32 = double_any(@as(i32, 7)); // 14
    const d2: i64 = double_any(@as(i64, 5)); // 10
    total += d1 + @intCast(d2); // 46 + 14 + 10 = 70

    return total; // 70
}
