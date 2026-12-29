const AlignedPair = struct {
    a: u8,
    b: i32 align(8),
};

const Handle = opaque {
    pub fn read_int(self: *@This()) i32 {
        const p: *volatile i32 = @ptrCast(self);
        return p.*;
    }
};

pub fn main() i32 {
    var total: i32 = 0;

    // Struct field align(8): a at 0, b at 8, size = 16
    if (@sizeOf(AlignedPair) == 16) {
        total += 10;
    }

    // Local variable align(16)
    var aligned_buf: [16]u8 align(16) = @splat(1);
    const addr: usize = @intFromPtr(&aligned_buf);
    if (addr % 16 == 0) {
        total += 10;
    }

    // Volatile pointer + opaque handle method
    var reg: i32 = 25;
    const vptr: *volatile i32 = &reg;
    vptr.* = 33;
    const h: *Handle = @ptrCast(&reg);
    total += h.read_int(); // +33 -> 53

    return total; // 53
}
