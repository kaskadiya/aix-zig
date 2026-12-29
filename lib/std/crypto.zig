// Cryptographic primitives (SHA-256, HMAC-SHA256, PRNG, constant-time compare) for AIX 4.3.

const mem = @import("mem.zig");
const math = @import("math.zig");

pub fn timingSafeEql(a: []const u8, b: []const u8) bool {
    if (a.len != b.len) {
        return false;
    }
    var diff: u8 = 0;
    var i: usize = 0;
    while (i < a.len) {
        diff = diff | (a[i] ^ b[i]);
        i += 1;
    }
    return diff == 0;
}

pub const Prng = struct {
    state: u32,

    pub fn init(seed: u32) Prng {
        const s: u32 = if (seed == 0) 0x9E3779B9 else seed;
        return Prng{ .state = s };
    }

    pub fn nextU32(self: *Prng) u32 {
        var x: u32 = self.state;
        x = x ^ (x << 13);
        x = x ^ (x >> 17);
        x = x ^ (x << 5);
        self.state = x;
        return x;
    }

    pub fn range(self: *Prng, upper_exclusive: u32) u32 {
        if (upper_exclusive <= 1) {
            return 0;
        }
        return self.nextU32() % upper_exclusive;
    }
};

fn sha256RoundConst(idx: usize) u32 {
    const k: [64]u32 = [64]u32{
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
    };
    return k[idx];
}

pub const Sha256 = struct {
    h: [8]u32,
    block: [64]u8,
    block_len: usize,
    total_bytes: u64,

    pub fn init() Sha256 {
        return Sha256{
            .h = [8]u32{
                0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
            },
            .block = @splat(0),
            .block_len = 0,
            .total_bytes = 0,
        };
    }

    fn compress(self: *Sha256) void {
        var w: [64]u32 = @splat(0);
        var i: usize = 0;
        while (i < 16) {
            const off: usize = i * 4;
            w[i] = mem.readIntBigU32(self.block[off .. off + 4]);
            i += 1;
        }
        while (i < 64) {
            const s0: u32 = math.rotr32(w[i - 15], 7) ^ math.rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const s1: u32 = math.rotr32(w[i - 2], 17) ^ math.rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] +% s0 +% w[i - 7] +% s1;
            i += 1;
        }

        var a: u32 = self.h[0];
        var b: u32 = self.h[1];
        var c: u32 = self.h[2];
        var d: u32 = self.h[3];
        var e: u32 = self.h[4];
        var f: u32 = self.h[5];
        var g: u32 = self.h[6];
        var hh: u32 = self.h[7];

        var r: usize = 0;
        while (r < 64) {
            const s1: u32 = math.rotr32(e, 6) ^ math.rotr32(e, 11) ^ math.rotr32(e, 25);
            const ch: u32 = (e & f) ^ ((~e) & g);
            const t1: u32 = hh +% s1 +% ch +% sha256RoundConst(r) +% w[r];
            const s0: u32 = math.rotr32(a, 2) ^ math.rotr32(a, 13) ^ math.rotr32(a, 22);
            const maj: u32 = (a & b) ^ (a & c) ^ (b & c);
            const t2: u32 = s0 +% maj;

            hh = g;
            g = f;
            f = e;
            e = d +% t1;
            d = c;
            c = b;
            b = a;
            a = t1 +% t2;
            r += 1;
        }

        self.h[0] = self.h[0] +% a;
        self.h[1] = self.h[1] +% b;
        self.h[2] = self.h[2] +% c;
        self.h[3] = self.h[3] +% d;
        self.h[4] = self.h[4] +% e;
        self.h[5] = self.h[5] +% f;
        self.h[6] = self.h[6] +% g;
        self.h[7] = self.h[7] +% hh;
    }

    pub fn update(self: *Sha256, data: []const u8) void {
        var i: usize = 0;
        while (i < data.len) {
            self.block[self.block_len] = data[i];
            self.block_len += 1;
            self.total_bytes = self.total_bytes + 1;
            if (self.block_len == 64) {
                self.compress();
                self.block_len = 0;
            }
            i += 1;
        }
    }

    pub fn final(self: *Sha256, out: []u8) void {
        const total_bits: u64 = self.total_bytes * 8;
        self.block[self.block_len] = 0x80;
        self.block_len += 1;

        if (self.block_len > 56) {
            while (self.block_len < 64) {
                self.block[self.block_len] = 0;
                self.block_len += 1;
            }
            self.compress();
            self.block_len = 0;
        }
        while (self.block_len < 56) {
            self.block[self.block_len] = 0;
            self.block_len += 1;
        }

        const hi_bits: u32 = @truncate(total_bits >> 32);
        const lo_bits: u32 = @truncate(total_bits);
        mem.writeIntBigU32(self.block[56..60], hi_bits);
        mem.writeIntBigU32(self.block[60..64], lo_bits);
        self.compress();

        var i: usize = 0;
        while (i < 8) {
            const off: usize = i * 4;
            mem.writeIntBigU32(out[off .. off + 4], self.h[i]);
            i += 1;
        }
    }
};

pub fn sha256(data: []const u8, out: []u8) void {
    var ctx: Sha256 = Sha256.init();
    ctx.update(data);
    ctx.final(out);
}

pub fn hmacSha256(key: []const u8, message: []const u8, out: []u8) void {
    var key_block: [64]u8 = @splat(0);
    if (key.len > 64) {
        sha256(key, key_block[0..32]);
    } else {
        var i: usize = 0;
        while (i < key.len) {
            key_block[i] = key[i];
            i += 1;
        }
    }

    var ipad: [64]u8 = @splat(0);
    var opad: [64]u8 = @splat(0);
    var j: usize = 0;
    while (j < 64) {
        ipad[j] = key_block[j] ^ 0x36;
        opad[j] = key_block[j] ^ 0x5C;
        j += 1;
    }

    var inner_digest: [32]u8 = @splat(0);
    var inner: Sha256 = Sha256.init();
    inner.update(ipad[0..64]);
    inner.update(message);
    inner.final(inner_digest[0..32]);

    var outer: Sha256 = Sha256.init();
    outer.update(opad[0..64]);
    outer.update(inner_digest[0..32]);
    outer.final(out);
}
