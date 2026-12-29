// High-level AIX 4.3 filesystem and File abstraction for Zig 0.17.1.

const posix = @import("posix.zig");
const heap = @import("heap.zig");

pub const FsError = error{
    OpenFailed,
    ReadFailed,
    WriteFailed,
    SeekFailed,
    UnlinkFailed,
    MkdirFailed,
    RmdirFailed,
    ChdirFailed,
    AccessFailed,
    DupFailed,
    OutOfMemory,
    FileTooBig,
};

pub const File = struct {
    handle: c_int,

    pub fn close(self: *File) void {
        if (self.handle >= 0) {
            posix.closeFd(self.handle);
            self.handle = -1;
        }
    }

    pub fn read(self: *const File, buf: []u8) posix.PosixError!usize {
        return posix.readFd(self.handle, buf);
    }

    pub fn write(self: *const File, data: []const u8) posix.PosixError!usize {
        return posix.writeFd(self.handle, data);
    }

    pub fn writeAll(self: *const File, data: []const u8) posix.PosixError!void {
        return posix.writeAll(self.handle, data);
    }

    pub fn seekTo(self: *const File, offset: isize) posix.PosixError!isize {
        return posix.seekFd(self.handle, offset, posix.SEEK_SET);
    }

    pub fn seekFromEnd(self: *const File, offset: isize) posix.PosixError!isize {
        return posix.seekFd(self.handle, offset, posix.SEEK_END);
    }

    pub fn readToEndAlloc(self: *const File, max_bytes: usize) FsError![]u8 {
        const end_pos: isize = try self.seekFromEnd(0);
        _ = try self.seekTo(0);
        const total_size: usize = @intCast(end_pos);
        if (total_size > max_bytes) {
            return error.FileTooBig;
        }
        const buf: []u8 = try heap.cAllocBytes(total_size);
        errdefer heap.cFreeBytes(buf);
        var offset: usize = 0;
        while (offset < total_size) {
            const n: usize = try self.read(buf[offset..total_size]);
            if (n == 0) {
                break;
            }
            offset += n;
        }
        return buf[0..offset];
    }
};

pub fn createFile(path: [*:0]const u8) posix.PosixError!File {
    const flags: c_int = posix.O_WRONLY | posix.O_CREAT | posix.O_TRUNC;
    const fd: c_int = try posix.openFile(path, flags, 0o644);
    return File{ .handle = fd };
}

pub fn openFileRead(path: [*:0]const u8) posix.PosixError!File {
    const fd: c_int = try posix.openFile(path, posix.O_RDONLY, 0);
    return File{ .handle = fd };
}

pub fn openFileReadWrite(path: [*:0]const u8) posix.PosixError!File {
    const fd: c_int = try posix.openFile(path, posix.O_RDWR, 0);
    return File{ .handle = fd };
}

pub fn deleteFile(path: [*:0]const u8) posix.PosixError!void {
    return posix.unlinkPath(path);
}

pub fn makeDir(path: [*:0]const u8) posix.PosixError!void {
    return posix.mkdirPath(path, 0o755);
}

pub fn deleteDir(path: [*:0]const u8) posix.PosixError!void {
    return posix.rmdirPath(path);
}

pub fn fileExists(path: [*:0]const u8) bool {
    posix.checkAccess(path, posix.F_OK) catch return false;
    return true;
}
