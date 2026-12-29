// Native standard library for Zig 0.17.1 on AIX 4.3.

pub const posix = @import("std/posix.zig");
pub const fmt = @import("std/fmt.zig");
pub const heap = @import("std/heap.zig");
pub const mem = @import("std/mem.zig");
pub const array_list = @import("std/array_list.zig");
pub const fs = @import("std/fs.zig");
pub const math = @import("std/math.zig");
pub const sort = @import("std/sort.zig");
pub const hash = @import("std/hash.zig");
pub const hash_map = @import("std/hash_map.zig");
pub const io = @import("std/io.zig");
pub const time = @import("std/time.zig");
pub const process = @import("std/process.zig");
pub const net = @import("std/net.zig");
pub const crypto = @import("std/crypto.zig");
pub const json = @import("std/json.zig");
pub const Build = @import("std/Build.zig");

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
    return mem.eql(T, a, b);
}

pub fn memSet(comptime T: type, dest: []T, value: T) void {
    mem.set(T, dest, value);
}

pub fn memCopy(comptime T: type, dest: []T, src: []const T) void {
    mem.copyForwards(T, dest, src);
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
