pub fn main() i32 {
    const opt: ?i32 = 18;
    const unwrapped: i32 = opt.?;

    const arr: [3]i32 = [3]i32{ 4, 8, 12 };
    const elem: i32 = arr[2];

    const q: i32 = 30 / 3;

    if (unwrapped == 0) {
        unreachable;
    }

    return unwrapped + elem + q; // 18 + 12 + 10 = 40
}
