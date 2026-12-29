// Non-cryptographic hash functions and checksums for Zig 0.17.1 on AIX 4.3.

pub fn fnv1a32(data: []const u8) u32 {
    var h: u32 = 2166136261;
    var i: usize = 0;
    while (i < data.len) {
        const b: u32 = @intCast(data[i]);
        h = h ^ b;
        h = h *% 16777619;
        i += 1;
    }
    return h;
}

pub fn djb2(data: []const u8) u32 {
    var h: u32 = 5381;
    var i: usize = 0;
    while (i < data.len) {
        const b: u32 = @intCast(data[i]);
        h = ((h << 5) +% h) +% b;
        i += 1;
    }
    return h;
}

pub fn adler32(data: []const u8) u32 {
    var a: u32 = 1;
    var b: u32 = 0;
    var i: usize = 0;
    while (i < data.len) {
        a = (a + @as(u32, @intCast(data[i]))) % 65521;
        b = (b + a) % 65521;
        i += 1;
    }
    return (b << 16) | a;
}

pub fn crc32(data: []const u8) u32 {
    var crc: u32 = 0xFFFFFFFF;
    var i: usize = 0;
    while (i < data.len) {
        const byte_val: u32 = @intCast(data[i]);
        crc = crc ^ byte_val;
        var bit: u32 = 0;
        while (bit < 8) {
            if ((crc & 1) != 0) {
                crc = (crc >> 1) ^ 0xEDB88320;
            } else {
                crc = crc >> 1;
            }
            bit += 1;
        }
        i += 1;
    }
    return crc ^ 0xFFFFFFFF;
}

pub fn hashU32(x_in: u32) u32 {
    var x: u32 = x_in;
    x = ((x >> 16) ^ x) *% 0x45D9F3B;
    x = ((x >> 16) ^ x) *% 0x45D9F3B;
    x = (x >> 16) ^ x;
    return x;
}
