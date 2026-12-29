pub fn main() i32 {
    const computed: i32 = blk: {
        var acc: i32 = 10;
        if (acc == 10) {
            break :blk acc + 15; // 25
        }
        break :blk 0;
    };

    var found: i32 = 0;
    outer: for (0..5) |i| {
        for (0..5) |j| {
            if (i == 2 and j == 3) {
                found = @intCast(i * 10 + j); // 23
                break :outer;
            }
        }
    }

    return computed + found; // 25 + 23 = 48
}
