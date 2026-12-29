const Counter = struct {
    total: i32,
    step: i32,

    pub fn base_value() i32 {
        return 5;
    }

    pub fn advance(self: *Counter, times: i32) void {
        self.total += self.step * times;
    }

    pub fn get(self: *Counter) i32 {
        return self.total;
    }
};

pub fn main() i32 {
    var c: Counter = Counter{ .total = Counter.base_value(), .step = 4 };
    c.advance(3); // 5 + 12 = 17
    c.advance(2); // 17 + 8 = 25
    return c.get(); // 25
}
