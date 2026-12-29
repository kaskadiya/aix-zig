// Minimal native standard library foundation for Zig 0.17.1 on AIX 4.3.

extern "c" fn write(fd: c_int, buf: [*]const u8, count: usize) isize;
extern "c" fn malloc(size: usize) ?[*]u8;
extern "c" fn free(ptr: [*]u8) void;

pub const TestError = error{
    TestUnexpectedResult,
};

pub const AllocError = error{
    OutOfMemory,
};

pub fn expect(condition: bool) TestError!void {
    if (!condition) {
        return error.TestUnexpectedResult;
    }
}

pub fn expectEqual(comptime T: type, expected: T, actual: T) TestError!void {
    if (expected != actual) {
        return error.TestUnexpectedResult;
    }
}

pub fn memEql(comptime T: type, a: []const T, b: []const T) bool {
    if (a.len != b.len) {
        return false;
    }
    for (0..a.len) |i| {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

pub fn memSet(comptime T: type, dest: []T, value: T) void {
    for (dest) |*slot| {
        slot.* = value;
    }
}

pub fn memCopy(comptime T: type, dest: []T, src: []const T) void {
    for (0..src.len) |i| {
        dest[i] = src[i];
    }
}

pub fn writeStdout(data: []const u8) isize {
    return write(1, data.ptr, data.len);
}

pub fn allocBytes(count: usize) AllocError![]u8 {
    const raw: ?[*]u8 = malloc(count);
    if (raw) |ptr| {
        return ptr[0..count];
    }
    return error.OutOfMemory;
}

pub fn freeBytes(slice: []u8) void {
    free(slice.ptr);
}
