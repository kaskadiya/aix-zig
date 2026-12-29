pub fn main() i32 {
    var sum: i32 = 0;
    var i: i32 = 1;
    while (i <= 10) : (i += 1) {
        if (i == 0) {
            continue;
        }
        sum += i;
    }
    return sum;
}
