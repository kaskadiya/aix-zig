const std = @import("../lib/std.zig");

test "std.fmt integer formatting and parsing" {
    var buf: [64]u8 = @splat(0);

    const dec: []u8 = try std.fmt.formatIntBuf(buf[0..64], -12345, 10, false);
    try std.expect(std.memEql(u8, dec, "-12345"));

    const zero_str: []u8 = try std.fmt.formatUintBuf(buf[0..64], 0, 10, false);
    try std.expect(std.memEql(u8, zero_str, "0"));

    const hex_up: []u8 = try std.fmt.formatUintBuf(buf[0..64], 0xDEAD, 16, true);
    try std.expect(std.memEql(u8, hex_up, "DEAD"));

    const hex_lo: []u8 = try std.fmt.formatUintBuf(buf[0..64], 0xbeef, 16, false);
    try std.expect(std.memEql(u8, hex_lo, "beef"));

    const bin_str: []u8 = try std.fmt.formatUintBuf(buf[0..64], 42, 2, false);
    try std.expect(std.memEql(u8, bin_str, "101010"));

    const parsed_neg: i64 = try std.fmt.parseInt64("-9876", 10);
    try std.expectEqual(i64, -9876, parsed_neg);

    const parsed_hex: u64 = try std.fmt.parseUint64("1A2b", 16);
    try std.expectEqual(u64, 0x1A2B, parsed_hex);

    var tiny: [2]u8 = @splat(0);
    var overflow_ok: bool = false;
    _ = std.fmt.formatIntBuf(tiny[0..2], 12345, 10, false) catch {
        overflow_ok = true;
    };
    try std.expect(overflow_ok);
}

test "std.fmt BufWriter composition" {
    var storage: [64]u8 = @splat(0);
    var w: std.fmt.BufWriter = std.fmt.BufWriter.init(storage[0..64]);

    try w.writeAll("AIX=");
    try w.writeInt(-43, 10, false);
    try w.writeByte(' ');
    try w.writeHex(255, true);

    try std.expect(std.memEql(u8, w.written(), "AIX=-43 0xFF"));

    w.reset();
    try w.writeAll("ok");
    try std.expect(std.memEql(u8, w.written(), "ok"));
}

test "std.heap FixedBufferAllocator and ArenaAllocator" {
    var backing: [32]u8 = @splat(0);
    var fba: std.heap.FixedBufferAllocator = std.heap.FixedBufferAllocator.init(backing[0..32]);

    const a: []u8 = try fba.allocBytes(5, 1);
    std.memSet(u8, a, 0x11);
    const b: []u8 = try fba.allocBytes(8, 8);
    std.memSet(u8, b, 0x22);

    try std.expectEqual(usize, 16, fba.usedBytes());
    try std.expectEqual(usize, 16, fba.remainingBytes());
    try std.expectEqual(u8, 0x11, a[4]);
    try std.expectEqual(u8, 0x22, b[7]);

    var oom_hit: bool = false;
    _ = fba.allocBytes(24, 1) catch {
        oom_hit = true;
    };
    try std.expect(oom_hit);

    fba.reset();
    try std.expectEqual(usize, 0, fba.usedBytes());

    var arena: std.heap.ArenaAllocator = std.heap.ArenaAllocator.init(64);
    defer arena.deinit();

    const s1: []u8 = try arena.allocBytes(40, 4);
    std.memSet(u8, s1, 0xAA);
    const s2: []u8 = try arena.allocBytes(48, 8);
    std.memSet(u8, s2, 0xBB);

    try std.expectEqual(u8, 0xAA, s1[0]);
    try std.expectEqual(u8, 0xAA, s1[39]);
    try std.expectEqual(u8, 0xBB, s2[0]);
    try std.expectEqual(u8, 0xBB, s2[47]);
}

test "std.posix file I/O, seek, unlink, pid, and env on AIX 4.3" {
    const pid: c_int = std.posix.currentPid();
    try std.expect(pid > 0);

    const path_env: ?[*:0]const u8 = std.posix.getEnv("PATH");
    try std.expect(path_env != null);

    const test_path: [*:0]const u8 = "/tmp/aix_zig_posix_test.txt";
    const flags_w: c_int = std.posix.O_WRONLY | std.posix.O_CREAT | std.posix.O_TRUNC;
    const fd_w: c_int = try std.posix.openFile(test_path, flags_w, 0o644);
    try std.posix.writeAll(fd_w, "AIX43-ZIG-STD");
    std.posix.closeFd(fd_w);

    try std.posix.checkAccess(test_path, std.posix.F_OK);

    const fd_r: c_int = try std.posix.openFile(test_path, std.posix.O_RDONLY, 0);
    const pos: isize = try std.posix.seekFd(fd_r, 6, std.posix.SEEK_SET);
    try std.expectEqual(isize, 6, pos);

    var rbuf: [32]u8 = @splat(0);
    const nread: usize = try std.posix.readFd(fd_r, rbuf[0..32]);
    std.posix.closeFd(fd_r);

    try std.expectEqual(usize, 7, nread);
    try std.expect(std.memEql(u8, rbuf[0..nread], "ZIG-STD"));

    try std.posix.unlinkPath(test_path);
}
