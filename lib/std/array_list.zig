// Generic dynamically-growing contiguous array list for Zig 0.17.1 on AIX 4.3.

const heap = @import("heap.zig");

extern "c" fn malloc(size: usize) ?[*]u8;
extern "c" fn free(ptr: [*]u8) void;

pub const AllocError = heap.AllocError;

pub fn ArrayList(comptime T: type) type {
    return struct {
        const Self = @This();

        ptr: ?[*]T,
        len: usize,
        capacity: usize,

        pub fn init() Self {
            return Self{
                .ptr = null,
                .len = 0,
                .capacity = 0,
            };
        }

        pub fn deinit(self: *Self) void {
            if (self.ptr) |p| {
                const raw: [*]u8 = @ptrCast(p);
                free(raw);
            }
            self.ptr = null;
            self.len = 0;
            self.capacity = 0;
        }

        pub fn items(self: *const Self) []T {
            if (self.ptr) |p| {
                return p[0..self.len];
            }
            var empty_ptr: [*]T = @ptrFromInt(4);
            return empty_ptr[0..0];
        }

        pub fn ensureCapacity(self: *Self, new_cap: usize) AllocError!void {
            if (new_cap <= self.capacity) {
                return;
            }
            var target_cap: usize = if (self.capacity == 0) 8 else self.capacity * 2;
            while (target_cap < new_cap) {
                target_cap = target_cap * 2;
            }
            const byte_count: usize = target_cap * @sizeOf(T);
            const raw: ?[*]u8 = malloc(byte_count);
            if (raw == null) {
                return error.OutOfMemory;
            }
            const new_buf: [*]T = @ptrCast(@alignCast(raw.?));
            if (self.ptr) |old_p| {
                var i: usize = 0;
                while (i < self.len) {
                    new_buf[i] = old_p[i];
                    i += 1;
                }
                const old_raw: [*]u8 = @ptrCast(old_p);
                free(old_raw);
            }
            self.ptr = new_buf;
            self.capacity = target_cap;
        }

        pub fn append(self: *Self, value: T) AllocError!void {
            try self.ensureCapacity(self.len + 1);
            const p: [*]T = self.ptr.?;
            p[self.len] = value;
            self.len += 1;
        }

        pub fn appendSlice(self: *Self, src: []const T) AllocError!void {
            try self.ensureCapacity(self.len + src.len);
            const p: [*]T = self.ptr.?;
            var i: usize = 0;
            while (i < src.len) {
                p[self.len + i] = src[i];
                i += 1;
            }
            self.len += src.len;
        }

        pub fn pop(self: *Self) ?T {
            if (self.len == 0) {
                return null;
            }
            self.len -= 1;
            const p: [*]T = self.ptr.?;
            return p[self.len];
        }

        pub fn clearRetainingCapacity(self: *Self) void {
            self.len = 0;
        }
    };
}
