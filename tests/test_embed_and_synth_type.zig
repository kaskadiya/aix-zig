const SynthU16 = @Type(.{
    .int = .{
        .signedness = .unsigned,
        .bits = 16,
    },
});

const SynthF32 = @Type(.{
    .float = .{
        .bits = 32,
    },
});

pub fn main() i32 {
    comptime {
        if (@sizeOf(SynthU16) != 2) @compileError("expected 2-byte SynthU16");
        if (@sizeOf(SynthF32) != 4) @compileError("expected 4-byte SynthF32");
    }

    const embedded: []const u8 = @embedFile("embedded_payload.txt");
    // "AIX-4.3-EMBED-DATA" has length 18, first byte 'A' (65)
    const v: SynthU16 = 30;
    const f: SynthF32 = 4.5;
    const fi: i32 = @intFromFloat(f); // 4
    var check_a: i32 = 0;
    if (embedded[0] == 'A' and embedded[17] == 'A') {
        check_a = 10;
    }

    return @as(i32, v) + fi + @intCast(embedded.len) + check_a; // 30 + 4 + 18 + 10 = 62
}
