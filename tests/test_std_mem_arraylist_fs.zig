const std = @import("../lib/std.zig");

test "std.mem search, trim, split, span, and endian helpers" {
    try std.expect(std.mem.startsWith(u8, "AIX 4.3 PowerPC", "AIX 4.3"));
    try std.expect(std.mem.endsWith(u8, "AIX 4.3 PowerPC", "PowerPC"));
    try std.expect(!std.mem.startsWith(u8, "AIX", "AIX 4.3"));

    const idx_p: ?usize = std.mem.indexOfScalar(u8, "abc-def-ghi", '-');
    try std.expectEqual(usize, 3, idx_p.?);

    const last_p: ?usize = std.mem.lastIndexOfScalar(u8, "abc-def-ghi", '-');
    try std.expectEqual(usize, 7, last_p.?);

    const sub_idx: ?usize = std.mem.indexOf(u8, "PowerPC 604 AIX", "604");
    try std.expectEqual(usize, 8, sub_idx.?);

    const trimmed: []const u8 = std.mem.trim("  \tAIX-ZIG\n ", " \t\n");
    try std.expect(std.mem.eql(u8, trimmed, "AIX-ZIG"));

    const cstr: [*:0]const u8 = "RS/6000";
    const sp: []const u8 = std.mem.span(cstr);
    try std.expectEqual(usize, 7, sp.len);
    try std.expect(std.mem.eql(u8, sp, "RS/6000"));

    var it: std.mem.SplitIterator = std.mem.SplitIterator.init("one:two:three", ':');
    const p1: []const u8 = it.next().?;
    const p2: []const u8 = it.next().?;
    const p3: []const u8 = it.next().?;
    try std.expect(std.mem.eql(u8, p1, "one"));
    try std.expect(std.mem.eql(u8, p2, "two"));
    try std.expect(std.mem.eql(u8, p3, "three"));
    try std.expect(it.next() == null);

    var raw4: [4]u8 = @splat(0);
    std.mem.writeIntBigU32(raw4[0..4], 0x12345678);
    try std.expectEqual(u32, 0x12345678, std.mem.readIntBigU32(raw4[0..4]));
    try std.expectEqual(u16, 0x1234, std.mem.readIntBigU16(raw4[0..2]));

    std.mem.writeIntLittleU32(raw4[0..4], 0xAABBCCDD);
    try std.expectEqual(u32, 0xAABBCCDD, std.mem.readIntLittleU32(raw4[0..4]));
    try std.expectEqual(u16, 0xCCDD, std.mem.readIntLittleU16(raw4[0..2]));
}

test "std.array_list.ArrayList(i32) and ArrayList(u8) dynamic growth" {
    var nums: std.array_list.ArrayList(i32) = std.array_list.ArrayList(i32).init();
    defer nums.deinit();

    var i: i32 = 1;
    while (i <= 20) {
        try nums.append(i * 10);
        i += 1;
    }

    try std.expectEqual(usize, 20, nums.len);
    const slice: []i32 = nums.items();
    try std.expectEqual(i32, 10, slice[0]);
    try std.expectEqual(i32, 200, slice[19]);

    const popped: ?i32 = nums.pop();
    try std.expectEqual(i32, 200, popped.?);
    try std.expectEqual(usize, 19, nums.len);

    var bytes: std.array_list.ArrayList(u8) = std.array_list.ArrayList(u8).init();
    defer bytes.deinit();
    try bytes.appendSlice("AIX ");
    try bytes.appendSlice("4.3");
    try std.expect(std.mem.eql(u8, bytes.items(), "AIX 4.3"));
}

test "std.fs high-level File create, write, readToEndAlloc, and dir ops" {
    const dir_path: [*:0]const u8 = "/tmp/aix_zig_fs_test_dir";
    const file_path: [*:0]const u8 = "/tmp/aix_zig_fs_test_dir/hello.txt";

    try std.fs.makeDir(dir_path);

    var out: std.fs.File = try std.fs.createFile(file_path);
    try out.writeAll("Hello AIX 4.3 FS!");
    out.close();

    try std.expect(std.fs.fileExists(file_path));

    var inp: std.fs.File = try std.fs.openFileRead(file_path);
    const contents: []u8 = try inp.readToEndAlloc(4096);
    defer std.heap.cFreeBytes(contents);
    inp.close();

    try std.expect(std.mem.eql(u8, contents, "Hello AIX 4.3 FS!"));

    try std.fs.deleteFile(file_path);
    try std.expect(!std.fs.fileExists(file_path));
    try std.fs.deleteDir(dir_path);
}
