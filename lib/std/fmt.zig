// Formatting and integer parsing library for Zig 0.17.1 on AIX 4.3.

pub const FormatError = error{
    NoSpaceLeft,
    InvalidBase,
    InvalidCharacter,
    Overflow,
};

fn digitToAscii(digit: u8, uppercase: bool) u8 {
    if (digit < 10) {
        return '0' + digit;
    }
    if (uppercase) {
        return 'A' + (digit - 10);
    }
    return 'a' + (digit - 10);
}

fn asciiToDigit(ch: u8) FormatError!u8 {
    if (ch >= '0' and ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' and ch <= 'f') {
        return 10 + (ch - 'a');
    }
    if (ch >= 'A' and ch <= 'F') {
        return 10 + (ch - 'A');
    }
    return error.InvalidCharacter;
}

pub fn formatUintBuf(buf: []u8, value: u64, base: u8, uppercase: bool) FormatError![]u8 {
    if (base < 2 or base > 16) {
        return error.InvalidBase;
    }
    var scratch: [64]u8 = @splat(0);
    var count: usize = 0;
    var n: u64 = value;
    const radix: u64 = @intCast(base);

    if (n == 0) {
        scratch[0] = '0';
        count = 1;
    } else {
        while (n > 0) {
            const rem: u8 = @intCast(n % radix);
            scratch[count] = digitToAscii(rem, uppercase);
            count += 1;
            n = n / radix;
        }
    }

    if (count > buf.len) {
        return error.NoSpaceLeft;
    }
    var i: usize = 0;
    while (i < count) {
        buf[i] = scratch[count - 1 - i];
        i += 1;
    }
    return buf[0..count];
}

pub fn formatIntBuf(buf: []u8, value: i64, base: u8, uppercase: bool) FormatError![]u8 {
    if (base < 2 or base > 16) {
        return error.InvalidBase;
    }
    if (value < 0) {
        if (buf.len < 2) {
            return error.NoSpaceLeft;
        }
        buf[0] = '-';
        const mag: u64 = @intCast(-value);
        const tail: []u8 = try formatUintBuf(buf[1..buf.len], mag, base, uppercase);
        return buf[0 .. 1 + tail.len];
    }
    const uval: u64 = @intCast(value);
    return formatUintBuf(buf, uval, base, uppercase);
}

pub fn parseUint64(text: []const u8, base: u8) FormatError!u64 {
    if (base < 2 or base > 16) {
        return error.InvalidBase;
    }
    if (text.len == 0) {
        return error.InvalidCharacter;
    }
    var acc: u64 = 0;
    const radix: u64 = @intCast(base);
    var i: usize = 0;
    while (i < text.len) {
        const d: u8 = try asciiToDigit(text[i]);
        if (d >= base) {
            return error.InvalidCharacter;
        }
        acc = acc * radix + @as(u64, @intCast(d));
        i += 1;
    }
    return acc;
}

pub fn parseInt64(text: []const u8, base: u8) FormatError!i64 {
    if (text.len == 0) {
        return error.InvalidCharacter;
    }
    if (text[0] == '-') {
        const rest: []const u8 = text[1..text.len];
        const mag: u64 = try parseUint64(rest, base);
        const signed_mag: i64 = @intCast(mag);
        return -signed_mag;
    }
    if (text[0] == '+') {
        const rest: []const u8 = text[1..text.len];
        const mag: u64 = try parseUint64(rest, base);
        return @intCast(mag);
    }
    const mag: u64 = try parseUint64(text, base);
    return @intCast(mag);
}

pub const BufWriter = struct {
    buffer: []u8,
    pos: usize,

    pub fn init(buffer: []u8) BufWriter {
        return BufWriter{
            .buffer = buffer,
            .pos = 0,
        };
    }

    pub fn reset(self: *BufWriter) void {
        self.pos = 0;
    }

    pub fn written(self: *const BufWriter) []const u8 {
        return self.buffer[0..self.pos];
    }

    pub fn writeByte(self: *BufWriter, b: u8) FormatError!void {
        if (self.pos >= self.buffer.len) {
            return error.NoSpaceLeft;
        }
        self.buffer[self.pos] = b;
        self.pos += 1;
    }

    pub fn writeAll(self: *BufWriter, bytes: []const u8) FormatError!void {
        if (self.pos + bytes.len > self.buffer.len) {
            return error.NoSpaceLeft;
        }
        var i: usize = 0;
        while (i < bytes.len) {
            self.buffer[self.pos + i] = bytes[i];
            i += 1;
        }
        self.pos += bytes.len;
    }

    pub fn writeUint(self: *BufWriter, value: u64, base: u8, uppercase: bool) FormatError!void {
        const rem_slice: []u8 = self.buffer[self.pos..self.buffer.len];
        const out: []u8 = try formatUintBuf(rem_slice, value, base, uppercase);
        self.pos += out.len;
    }

    pub fn writeInt(self: *BufWriter, value: i64, base: u8, uppercase: bool) FormatError!void {
        const rem_slice: []u8 = self.buffer[self.pos..self.buffer.len];
        const out: []u8 = try formatIntBuf(rem_slice, value, base, uppercase);
        self.pos += out.len;
    }

    pub fn writeHex(self: *BufWriter, value: u64, uppercase: bool) FormatError!void {
        try self.writeAll("0x");
        try self.writeUint(value, 16, uppercase);
    }
};
