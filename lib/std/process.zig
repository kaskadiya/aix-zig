// Process control, environment, and working directory utilities for AIX 4.3.

const mem = @import("mem.zig");
const posix = @import("posix.zig");

pub const ProcessError = error{
    ForkFailed,
    WaitFailed,
    GetCwdFailed,
    CommandFailed,
};

extern "c" fn fork() c_int;
extern "c" fn waitpid(pid: c_int, status_ptr: *c_int, options: c_int) c_int;
extern "c" fn getcwd(buf: [*]u8, size: usize) ?[*]u8;
extern "c" fn system(command: [*:0]const u8) c_int;

pub fn currentWorkingDir(buf: []u8) ProcessError![]u8 {
    const res: ?[*]u8 = getcwd(buf.ptr, buf.len);
    if (res == null) {
        return error.GetCwdFailed;
    }
    var len: usize = 0;
    while (len < buf.len and buf[len] != 0) {
        len += 1;
    }
    return buf[0..len];
}

pub fn getEnvSlice(name: [*:0]const u8) ?[]const u8 {
    const raw: ?[*:0]const u8 = posix.getEnv(name);
    if (raw) |p| {
        return mem.span(p);
    }
    return null;
}

pub fn forkProcess() ProcessError!c_int {
    const pid: c_int = fork();
    if (pid < 0) {
        return error.ForkFailed;
    }
    return pid;
}

pub fn waitPidExitCode(pid: c_int) ProcessError!c_int {
    var status: c_int = 0;
    const w: c_int = waitpid(pid, &status, 0);
    if (w < 0) {
        return error.WaitFailed;
    }
    // POSIX WEXITSTATUS(status) = (status >> 8) & 0xFF
    return (status >> 8) & 0xFF;
}

pub fn runShellCommand(command: [*:0]const u8) ProcessError!c_int {
    const status: c_int = system(command);
    if (status < 0) {
        return error.CommandFailed;
    }
    return (status >> 8) & 0xFF;
}

pub fn exit(code: c_int) noreturn {
    posix.exitProcess(code);
}
