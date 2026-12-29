// Memory, slice, string, and byte-order utilities for Zig 0.17.1 on AIX 4.3.

pub fn eql(comptime T: type, a: []const T, b: []const T) bool {
    if (a.len != b.len) {
        return false;
    }
    var i: usize = 0;
    while (i < a.len) {
        if (a[i] != b[i]) {
            return false;
        }
        i += 1;
    }
    return true;
}

pub fn set(comptime T: type, dest: []T, value: T) void {
    var i: usize = 0;
    while (i < dest.len) {
        dest[i] = value;
        i += 1;
    }
}

pub fn copyForwards(comptime T: type, dest: []T, src: []const T) void {
    var i: usize = 0;
    while (i < src.len) {
        dest[i] = src[i];
        i += 1;
    }
}

pub fn copyBackwards(comptime T: type, dest: []T, src: []const T) void {
    var i: usize = src.len;
    while (i > 0) {
        i -= 1;
        dest[i] = src[i];
    }
}

pub fn startsWith(comptime T: type, haystack: []const T, needle: []const T) bool {
    if (needle.len > haystack.len) {
        return false;
    }
    return eql(T, haystack[0..needle.len], needle);
}

pub fn endsWith(comptime T: type, haystack: []const T, needle: []const T) bool {
    if (needle.len > haystack.len) {
        return false;
    }
    const start: usize = haystack.len - needle.len;
    return eql(T, haystack[start..haystack.len], needle);
}

pub fn indexOfScalar(comptime T: type, slice: []const T, value: T) ?usize {
    var i: usize = 0;
    while (i < slice.len) {
        if (slice[i] == value) {
            return i;
        }
        i += 1;
    }
    return null;
}

pub fn lastIndexOfScalar(comptime T: type, slice: []const T, value: T) ?usize {
    var i: usize = slice.len;
    while (i > 0) {
        i -= 1;
        if (slice[i] == value) {
            return i;
        }
    }
    return null;
}

pub fn indexOf(comptime T: type, haystack: []const T, needle: []const T) ?usize {
    if (needle.len == 0) {
        return 0;
    }
    if (needle.len > haystack.len) {
        return null;
    }
    const limit: usize = haystack.len - needle.len + 1;
    var i: usize = 0;
    while (i < limit) {
        if (eql(T, haystack[i .. i + needle.len], needle)) {
            return i;
        }
        i += 1;
    }
    return null;
}

pub fn trimLeft(slice: []const u8, values_to_strip: []const u8) []const u8 {
    var begin: usize = 0;
    while (begin < slice.len) {
        if (indexOfScalar(u8, values_to_strip, slice[begin]) == null) {
            break;
        }
        begin += 1;
    }
    return slice[begin..slice.len];
}

pub fn trimRight(slice: []const u8, values_to_strip: []const u8) []const u8 {
    var end: usize = slice.len;
    while (end > 0) {
        if (indexOfScalar(u8, values_to_strip, slice[end - 1]) == null) {
            break;
        }
        end -= 1;
    }
    return slice[0..end];
}

pub fn trim(slice: []const u8, values_to_strip: []const u8) []const u8 {
    return trimRight(trimLeft(slice, values_to_strip), values_to_strip);
}

pub fn span(ptr: [*:0]const u8) []const u8 {
    var len: usize = 0;
    while (ptr[len] != 0) {
        len += 1;
    }
    return ptr[0..len];
}

pub const SplitIterator = struct {
    buffer: []const u8,
    index: usize,
    delimiter: u8,
    done: bool,

    pub fn init(buffer: []const u8, delimiter: u8) SplitIterator {
        return SplitIterator{
            .buffer = buffer,
            .index = 0,
            .delimiter = delimiter,
            .done = false,
        };
    }

    pub fn next(self: *SplitIterator) ?[]const u8 {
        if (self.done) {
            return null;
        }
        const start: usize = self.index;
        var i: usize = start;
        while (i < self.buffer.len) {
            if (self.buffer[i] == self.delimiter) {
                self.index = i + 1;
                return self.buffer[start..i];
            }
            i += 1;
        }
        self.done = true;
        self.index = self.buffer.len;
        return self.buffer[start..self.buffer.len];
    }
};

// Explicit big-endian and little-endian integer encoding helpers.
pub fn readIntBigU16(bytes: []const u8) u16 {
    const hi: u16 = @intCast(bytes[0]);
    const lo: u16 = @intCast(bytes[1]);
    return (hi << 8) | lo;
}

pub fn readIntLittleU16(bytes: []const u8) u16 {
    const lo: u16 = @intCast(bytes[0]);
    const hi: u16 = @intCast(bytes[1]);
    return (hi << 8) | lo;
}

pub fn readIntBigU32(bytes: []const u8) u32 {
    const b0: u32 = @intCast(bytes[0]);
    const b1: u32 = @intCast(bytes[1]);
    const b2: u32 = @intCast(bytes[2]);
    const b3: u32 = @intCast(bytes[3]);
    return (b0 << 24) | (b1 << 16) | (b2 << 8) | b3;
}

pub fn readIntLittleU32(bytes: []const u8) u32 {
    const b0: u32 = @intCast(bytes[0]);
    const b1: u32 = @intCast(bytes[1]);
    const b2: u32 = @intCast(bytes[2]);
    const b3: u32 = @intCast(bytes[3]);
    return (b3 << 24) | (b2 << 16) | (b1 << 8) | b0;
}

pub fn writeIntBigU32(buf: []u8, value: u32) void {
    buf[0] = @truncate(value >> 24);
    buf[1] = @truncate(value >> 16);
    buf[2] = @truncate(value >> 8);
    buf[3] = @truncate(value);
}

pub fn writeIntLittleU32(buf: []u8, value: u32) void {
    buf[0] = @truncate(value);
    buf[1] = @truncate(value >> 8);
    buf[2] = @truncate(value >> 16);
    buf[3] = @truncate(value >> 24);
}
