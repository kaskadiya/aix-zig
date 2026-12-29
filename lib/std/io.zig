// Buffered I/O and fixed-buffer streams for Zig 0.17.1 on AIX 4.3.

const posix = @import("posix.zig");
const fmt = @import("fmt.zig");

pub const IoError = error{
    ReadFailed,
    WriteFailed,
    EndOfStream,
    StreamTooLong,
    NoSpaceLeft,
};

pub const BufferedWriter = struct {
    fd: c_int,
    buffer: []u8,
    end: usize,

    pub fn init(fd: c_int, buffer: []u8) BufferedWriter {
        return BufferedWriter{
            .fd = fd,
            .buffer = buffer,
            .end = 0,
        };
    }

    pub fn bufferedLen(self: *const BufferedWriter) usize {
        return self.end;
    }

    pub fn flush(self: *BufferedWriter) IoError!void {
        if (self.end == 0) {
            return;
        }
        posix.writeAll(self.fd, self.buffer[0..self.end]) catch return error.WriteFailed;
        self.end = 0;
    }

    pub fn writeByte(self: *BufferedWriter, b: u8) IoError!void {
        if (self.end >= self.buffer.len) {
            try self.flush();
        }
        self.buffer[self.end] = b;
        self.end += 1;
    }

    pub fn writeAll(self: *BufferedWriter, data: []const u8) IoError!void {
        var i: usize = 0;
        while (i < data.len) {
            if (self.end >= self.buffer.len) {
                try self.flush();
            }
            self.buffer[self.end] = data[i];
            self.end += 1;
            i += 1;
        }
    }

    pub fn writeInt(self: *BufferedWriter, value: i64, base: u8) IoError!void {
        var scratch: [64]u8 = @splat(0);
        const s: []u8 = fmt.formatIntBuf(scratch[0..64], value, base, false) catch return error.WriteFailed;
        try self.writeAll(s);
    }
};

pub const BufferedReader = struct {
    fd: c_int,
    buffer: []u8,
    start: usize,
    end: usize,

    pub fn init(fd: c_int, buffer: []u8) BufferedReader {
        return BufferedReader{
            .fd = fd,
            .buffer = buffer,
            .start = 0,
            .end = 0,
        };
    }

    fn refill(self: *BufferedReader) IoError!usize {
        self.start = 0;
        const n: usize = posix.readFd(self.fd, self.buffer) catch return error.ReadFailed;
        self.end = n;
        return n;
    }

    pub fn readByte(self: *BufferedReader) IoError!u8 {
        if (self.start >= self.end) {
            const n: usize = try self.refill();
            if (n == 0) {
                return error.EndOfStream;
            }
        }
        const b: u8 = self.buffer[self.start];
        self.start += 1;
        return b;
    }

    pub fn readUntilDelimiter(self: *BufferedReader, out: []u8, delimiter: u8) IoError![]u8 {
        var count: usize = 0;
        while (true) {
            const b: u8 = self.readByte() catch {
                if (count > 0) {
                    return out[0..count];
                }
                return error.EndOfStream;
            };
            if (b == delimiter) {
                return out[0..count];
            }
            if (count >= out.len) {
                return error.StreamTooLong;
            }
            out[count] = b;
            count += 1;
        }
    }
};

pub const FixedBufferStream = struct {
    buffer: []u8,
    pos: usize,

    pub fn init(buffer: []u8) FixedBufferStream {
        return FixedBufferStream{
            .buffer = buffer,
            .pos = 0,
        };
    }

    pub fn reset(self: *FixedBufferStream) void {
        self.pos = 0;
    }

    pub fn getPos(self: *const FixedBufferStream) usize {
        return self.pos;
    }

    pub fn seekTo(self: *FixedBufferStream, new_pos: usize) void {
        if (new_pos > self.buffer.len) {
            self.pos = self.buffer.len;
        } else {
            self.pos = new_pos;
        }
    }

    pub fn getWritten(self: *const FixedBufferStream) []const u8 {
        return self.buffer[0..self.pos];
    }

    pub fn writeAll(self: *FixedBufferStream, data: []const u8) IoError!void {
        if (self.pos + data.len > self.buffer.len) {
            return error.NoSpaceLeft;
        }
        var i: usize = 0;
        while (i < data.len) {
            self.buffer[self.pos + i] = data[i];
            i += 1;
        }
        self.pos += data.len;
    }

    pub fn read(self: *FixedBufferStream, dest: []u8) usize {
        const avail: usize = self.buffer.len - self.pos;
        const n: usize = if (dest.len < avail) dest.len else avail;
        var i: usize = 0;
        while (i < n) {
            dest[i] = self.buffer[self.pos + i];
            i += 1;
        }
        self.pos += n;
        return n;
    }
};
