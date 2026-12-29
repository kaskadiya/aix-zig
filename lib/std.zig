// Native standard library for Zig 0.17.1 on AIX 4.3.

pub const posix = @import("std/posix.zig");
pub const fmt = @import("std/fmt.zig");
pub const heap = @import("std/heap.zig");

pub const TestError = error{
    TestUnexpectedResult,
};

pub const AllocError = heap.AllocError;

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
    const written: usize = posix.writeFd(posix.STDOUT_FILENO, data) catch return -1;
    return @intCast(written);
}

pub fn allocBytes(count: usize) AllocError![]u8 {
    return heap.cAllocBytes(count);
}

pub fn freeBytes(slice: []u8) void {
    heap.cFreeBytes(slice);
}
