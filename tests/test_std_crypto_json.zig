const std = @import("../lib/std.zig");

test "std.crypto SHA-256, HMAC-SHA256, PRNG, and timingSafeEql" {
    // NIST FIPS 180-4 SHA-256("") = e3b0c442 98fc1c14 ... 7852b855
    var d_empty: [32]u8 = @splat(0);
    std.crypto.sha256("", d_empty[0..32]);
    try std.expectEqual(u8, 0xe3, d_empty[0]);
    try std.expectEqual(u8, 0xb0, d_empty[1]);
    try std.expectEqual(u8, 0xc4, d_empty[2]);
    try std.expectEqual(u8, 0x42, d_empty[3]);
    try std.expectEqual(u8, 0x55, d_empty[31]);

    // NIST FIPS 180-4 SHA-256("abc") = ba7816bf 8f01cfea ... 15ad
    var d_abc: [32]u8 = @splat(0);
    std.crypto.sha256("abc", d_abc[0..32]);
    try std.expectEqual(u8, 0xba, d_abc[0]);
    try std.expectEqual(u8, 0x78, d_abc[1]);
    try std.expectEqual(u8, 0x16, d_abc[2]);
    try std.expectEqual(u8, 0xbf, d_abc[3]);
    try std.expectEqual(u8, 0x15, d_abc[30]);
    try std.expectEqual(u8, 0xad, d_abc[31]);

    // RFC 4231 Test Case 2: HMAC-SHA256("Jefe", "what do ya want for nothing?")
    // = 5bdcc146 bf60754e ... 3843
    var mac: [32]u8 = @splat(0);
    std.crypto.hmacSha256("Jefe", "what do ya want for nothing?", mac[0..32]);
    try std.expectEqual(u8, 0x5b, mac[0]);
    try std.expectEqual(u8, 0xdc, mac[1]);
    try std.expectEqual(u8, 0xc1, mac[2]);
    try std.expectEqual(u8, 0x46, mac[3]);
    try std.expectEqual(u8, 0x38, mac[30]);
    try std.expectEqual(u8, 0x43, mac[31]);

    try std.expect(std.crypto.timingSafeEql(d_abc[0..32], d_abc[0..32]));
    try std.expect(!std.crypto.timingSafeEql(d_abc[0..32], d_empty[0..32]));

    var rng: std.crypto.Prng = std.crypto.Prng.init(12345);
    const r1: u32 = rng.nextU32();
    const r2: u32 = rng.nextU32();
    try std.expect(r1 != r2);
    try std.expect(rng.range(100) < 100);
}

test "std.json serialization, scanning, and field parsing" {
    var out_buf: [128]u8 = @splat(0);
    var jw: std.json.JsonWriter = std.json.JsonWriter.init(out_buf[0..128]);

    try jw.beginObject();
    try jw.writeFieldKey("os");
    try jw.writeString("AIX");
    try jw.writeFieldKey("version");
    try jw.writeInt(43);
    try jw.writeFieldKey("powerpc");
    try jw.writeBool(true);
    try jw.endObject();

    const doc: []const u8 = jw.written();
    try std.expect(std.mem.eql(u8, doc, "{\"os\":\"AIX\",\"version\":43,\"powerpc\":true}"));

    const os_val: []const u8 = try std.json.findObjectFieldRaw(doc, "os");
    try std.expect(std.mem.eql(u8, os_val, "AIX"));

    const ver_val: i64 = try std.json.parseIntField(doc, "version");
    try std.expectEqual(i64, 43, ver_val);

    const ppc_val: bool = try std.json.parseBoolField(doc, "powerpc");
    try std.expect(ppc_val);
}
