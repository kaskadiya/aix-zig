// Native AIX 4.3 POSIX system bindings for Zig 0.17.1 (32-bit PowerPC).

pub const STDIN_FILENO: c_int = 0;
pub const STDOUT_FILENO: c_int = 1;
pub const STDERR_FILENO: c_int = 2;

// AIX 4.3 <fcntl.h> file access and creation flags.
pub const O_RDONLY: c_int = 0;
pub const O_WRONLY: c_int = 1;
pub const O_RDWR: c_int = 2;
pub const O_NONBLOCK: c_int = 4;
pub const O_APPEND: c_int = 8;
pub const O_CREAT: c_int = 256;
pub const O_TRUNC: c_int = 512;
pub const O_EXCL: c_int = 1024;

// AIX 4.3 <unistd.h> seek origins.
pub const SEEK_SET: c_int = 0;
pub const SEEK_CUR: c_int = 1;
pub const SEEK_END: c_int = 2;

// AIX 4.3 <unistd.h> access() mode bits.
pub const F_OK: c_int = 0;
pub const X_OK: c_int = 1;
pub const W_OK: c_int = 2;
pub const R_OK: c_int = 4;

pub const PosixError = error{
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
};

extern "c" fn open(path: [*:0]const u8, oflag: c_int, mode: u32) c_int;
extern "c" fn close(fd: c_int) c_int;
extern "c" fn read(fd: c_int, buf: [*]u8, count: usize) isize;
extern "c" fn write(fd: c_int, buf: [*]const u8, count: usize) isize;
extern "c" fn lseek(fd: c_int, offset: isize, whence: c_int) isize;
extern "c" fn unlink(path: [*:0]const u8) c_int;
extern "c" fn mkdir(path: [*:0]const u8, mode: u32) c_int;
extern "c" fn rmdir(path: [*:0]const u8) c_int;
extern "c" fn chdir(path: [*:0]const u8) c_int;
extern "c" fn access(path: [*:0]const u8, amode: c_int) c_int;
extern "c" fn dup(fd: c_int) c_int;
extern "c" fn getpid() c_int;
extern "c" fn getppid() c_int;
extern "c" fn getuid() u32;
extern "c" fn getenv(name: [*:0]const u8) ?[*:0]const u8;
extern "c" fn _exit(status: c_int) noreturn;

pub fn openFile(path: [*:0]const u8, flags: c_int, mode: u32) PosixError!c_int {
    const fd: c_int = open(path, flags, mode);
    if (fd < 0) {
        return error.OpenFailed;
    }
    return fd;
}

pub fn closeFd(fd: c_int) void {
    _ = close(fd);
}

pub fn readFd(fd: c_int, buf: []u8) PosixError!usize {
    const n: isize = read(fd, buf.ptr, buf.len);
    if (n < 0) {
        return error.ReadFailed;
    }
    return @intCast(n);
}

pub fn writeFd(fd: c_int, data: []const u8) PosixError!usize {
    const n: isize = write(fd, data.ptr, data.len);
    if (n < 0) {
        return error.WriteFailed;
    }
    return @intCast(n);
}

pub fn writeAll(fd: c_int, data: []const u8) PosixError!void {
    var written: usize = 0;
    while (written < data.len) {
        const chunk: []const u8 = data[written..data.len];
        const n: usize = try writeFd(fd, chunk);
        if (n == 0) {
            return error.WriteFailed;
        }
        written += n;
    }
}

pub fn seekFd(fd: c_int, offset: isize, whence: c_int) PosixError!isize {
    const pos: isize = lseek(fd, offset, whence);
    if (pos < 0) {
        return error.SeekFailed;
    }
    return pos;
}

pub fn unlinkPath(path: [*:0]const u8) PosixError!void {
    if (unlink(path) != 0) {
        return error.UnlinkFailed;
    }
}

pub fn mkdirPath(path: [*:0]const u8, mode: u32) PosixError!void {
    if (mkdir(path, mode) != 0) {
        return error.MkdirFailed;
    }
}

pub fn rmdirPath(path: [*:0]const u8) PosixError!void {
    if (rmdir(path) != 0) {
        return error.RmdirFailed;
    }
}

pub fn chdirPath(path: [*:0]const u8) PosixError!void {
    if (chdir(path) != 0) {
        return error.ChdirFailed;
    }
}

pub fn checkAccess(path: [*:0]const u8, mode: c_int) PosixError!void {
    if (access(path, mode) != 0) {
        return error.AccessFailed;
    }
}

pub fn dupFd(fd: c_int) PosixError!c_int {
    const next_fd: c_int = dup(fd);
    if (next_fd < 0) {
        return error.DupFailed;
    }
    return next_fd;
}

pub fn currentPid() c_int {
    return getpid();
}

pub fn parentPid() c_int {
    return getppid();
}

pub fn currentUid() u32 {
    return getuid();
}

pub fn getEnv(name: [*:0]const u8) ?[*:0]const u8 {
    return getenv(name);
}

pub fn exitProcess(status: c_int) noreturn {
    _exit(status);
}
