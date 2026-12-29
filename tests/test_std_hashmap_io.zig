const std = @import("../lib/std.zig");

test "std.hash_map StringHashMap and IntHashMap put, get, resize, remove" {
    var smap: std.hash_map.StringHashMap(i32) = std.hash_map.StringHashMap(i32).init();
    defer smap.deinit();

    try smap.put("aix", 43);
    try smap.put("ppc", 604);
    try smap.put("zig", 17);
    try smap.put("aix", 430);

    try std.expectEqual(usize, 3, smap.count());
    try std.expectEqual(i32, 430, smap.get("aix").?);
    try std.expectEqual(i32, 604, smap.get("ppc").?);
    try std.expect(smap.get("missing") == null);
    try std.expect(smap.contains("zig"));
    try std.expect(smap.remove("ppc"));
    try std.expect(!smap.contains("ppc"));
    try std.expectEqual(usize, 2, smap.count());

    var imap: std.hash_map.IntHashMap(i32, i32) = std.hash_map.IntHashMap(i32, i32).init();
    defer imap.deinit();

    var k: i32 = 0;
    while (k < 25) {
        try imap.put(k, k * k);
        k += 1;
    }
    try std.expectEqual(usize, 25, imap.count());
    try std.expectEqual(i32, 576, imap.get(24).?);
    try std.expect(imap.remove(12));
    try std.expect(imap.get(12) == null);
    try std.expectEqual(usize, 24, imap.count());
}

test "std.io BufferedWriter, BufferedReader, and FixedBufferStream" {
    var stream_buf: [32]u8 = @splat(0);
    var fbs: std.io.FixedBufferStream = std.io.FixedBufferStream.init(stream_buf[0..32]);
    try fbs.writeAll("POWER-AIX");
    try std.expect(std.mem.eql(u8, fbs.getWritten(), "POWER-AIX"));

    fbs.seekTo(6);
    var out3: [3]u8 = @splat(0);
    const n3: usize = fbs.read(out3[0..3]);
    try std.expectEqual(usize, 3, n3);
    try std.expect(std.mem.eql(u8, out3[0..3], "AIX"));

    const path: [*:0]const u8 = "/tmp/aix_zig_io_test.txt";
    var wf: std.fs.File = try std.fs.createFile(path);
    var wbuf: [16]u8 = @splat(0);
    var bw: std.io.BufferedWriter = std.io.BufferedWriter.init(wf.handle, wbuf[0..16]);
    try bw.writeAll("line1\nval=");
    try bw.writeInt(43, 10);
    try bw.writeByte('\n');
    try bw.flush();
    wf.close();

    var rf: std.fs.File = try std.fs.openFileRead(path);
    var rbuf: [8]u8 = @splat(0);
    var br: std.io.BufferedReader = std.io.BufferedReader.init(rf.handle, rbuf[0..8]);
    var line_buf: [32]u8 = @splat(0);

    const l1: []u8 = try br.readUntilDelimiter(line_buf[0..32], '\n');
    try std.expect(std.mem.eql(u8, l1, "line1"));
    const l2: []u8 = try br.readUntilDelimiter(line_buf[0..32], '\n');
    try std.expect(std.mem.eql(u8, l2, "val=43"));

    rf.close();
    try std.fs.deleteFile(path);
}
