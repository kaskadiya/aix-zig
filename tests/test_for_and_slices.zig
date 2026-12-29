fn sum_slice(items: []i32) i32 {
    var total: i32 = 0;
    for (items) |val| {
        total += val;
    }
    return total;
}

fn double_slice(items: []i32) void {
    for (items) |*ptr| {
        ptr.* = ptr.* * 2;
    }
}

pub fn main() i32 {
    var data: [5]i32 = [5]i32{ 1, 2, 3, 4, 5 };
    const mid: []i32 = data[1..4]; // { 2, 3, 4 }
    double_slice(mid);             // { 4, 6, 8 }

    var acc: i32 = sum_slice(mid); // 18
    for (0..4) |i| {
        acc += @intCast(i);        // +0+1+2+3 = 6 -> 24
    }
    for (mid, 0..) |val, idx| {
        if (idx == 2) {
            acc += val;            // +8 -> 32
        }
    }
    return acc; // 32
}
