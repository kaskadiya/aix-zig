const std = @import("../lib/std.zig");

test "std.time timestamps and Timer on AIX 4.3" {
    const ts: i64 = std.time.timestamp();
    try std.expect(ts > 0);

    var timer: std.time.Timer = std.time.Timer.start();
    std.time.sleepMicros(5000);
    const elapsed: i64 = timer.readMicros();
    try std.expect(elapsed >= 0);

    const lap: i64 = timer.lapMicros();
    try std.expect(lap >= 0);
}

test "std.process cwd, env, and fork/waitpid on AIX 4.3" {
    var cwd_buf: [256]u8 = @splat(0);
    const cwd: []u8 = try std.process.currentWorkingDir(cwd_buf[0..256]);
    try std.expect(cwd.len > 0);
    try std.expectEqual(u8, '/', cwd[0]);

    const path_env: []const u8 = std.process.getEnvSlice("PATH").?;
    try std.expect(path_env.len > 0);

    const child_pid: c_int = try std.process.forkProcess();
    if (child_pid == 0) {
        std.process.exit(27);
    }
    const code: c_int = try std.process.waitPidExitCode(child_pid);
    try std.expectEqual(c_int, 27, code);
}

test "std.net loopback TCP server and client echo on AIX 4.3" {
    const addr: std.net.Ip4Address = std.net.Ip4Address.loopback(0);
    var listener: std.net.TcpListener = try std.net.TcpListener.bindAndListen(&addr, 4);
    defer listener.close();

    const bound_port: u16 = try listener.localPort();
    try std.expect(bound_port > 0);

    const pid: c_int = try std.process.forkProcess();
    if (pid == 0) {
        listener.close();
        const target: std.net.Ip4Address = std.net.Ip4Address.loopback(bound_port);
        var client: std.net.TcpStream = std.net.TcpStream.connect(&target) catch {
            std.process.exit(11);
        };
        client.writeAll("PING-AIX") catch {
            std.process.exit(12);
        };
        var reply: [16]u8 = @splat(0);
        const rn: usize = client.read(reply[0..16]) catch {
            std.process.exit(13);
        };
        client.close();
        if (std.mem.eql(u8, reply[0..rn], "PONG-AIX")) {
            std.process.exit(0);
        }
        std.process.exit(14);
    }

    var srv: std.net.TcpStream = try listener.acceptClient();
    defer srv.close();
    var req: [16]u8 = @splat(0);
    const n: usize = try srv.read(req[0..16]);
    try std.expect(std.mem.eql(u8, req[0..n], "PING-AIX"));
    try srv.writeAll("PONG-AIX");

    const client_exit: c_int = try std.process.waitPidExitCode(pid);
    try std.expectEqual(c_int, 0, client_exit);
}
