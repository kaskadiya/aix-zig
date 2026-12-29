// Generic open-addressing hash maps for Zig 0.17.1 on AIX 4.3.

const mem = @import("mem.zig");
const hash = @import("hash.zig");
const heap = @import("heap.zig");

extern "c" fn malloc(size: usize) ?[*]u8;
extern "c" fn free(ptr: [*]u8) void;

pub const AllocError = heap.AllocError;

const SLOT_EMPTY: u8 = 0;
const SLOT_OCCUPIED: u8 = 1;
const SLOT_TOMBSTONE: u8 = 2;

pub fn StringHashMap(comptime V: type) type {
    return struct {
        const Self = @This();

        states: ?[*]u8,
        key_ptrs: ?[*][*]const u8,
        key_lens: ?[*]usize,
        values: ?[*]V,
        capacity: usize,
        size: usize,
        used_slots: usize,

        pub fn init() Self {
            return Self{
                .states = null,
                .key_ptrs = null,
                .key_lens = null,
                .values = null,
                .capacity = 0,
                .size = 0,
                .used_slots = 0,
            };
        }

        pub fn deinit(self: *Self) void {
            if (self.states) |p| {
                free(p);
            }
            if (self.key_ptrs) |p| {
                const raw: [*]u8 = @ptrCast(p);
                free(raw);
            }
            if (self.key_lens) |p| {
                const raw: [*]u8 = @ptrCast(p);
                free(raw);
            }
            if (self.values) |p| {
                const raw: [*]u8 = @ptrCast(p);
                free(raw);
            }
            self.states = null;
            self.key_ptrs = null;
            self.key_lens = null;
            self.values = null;
            self.capacity = 0;
            self.size = 0;
            self.used_slots = 0;
        }

        pub fn count(self: *const Self) usize {
            return self.size;
        }

        pub fn clearRetainingCapacity(self: *Self) void {
            if (self.states) |st| {
                var i: usize = 0;
                while (i < self.capacity) {
                    st[i] = SLOT_EMPTY;
                    i += 1;
                }
            }
            self.size = 0;
            self.used_slots = 0;
        }

        fn grow(self: *Self, new_cap: usize) AllocError!void {
            const raw_st: ?[*]u8 = malloc(new_cap);
            if (raw_st == null) {
                return error.OutOfMemory;
            }
            const raw_kp: ?[*]u8 = malloc(new_cap * @sizeOf([*]const u8));
            if (raw_kp == null) {
                free(raw_st.?);
                return error.OutOfMemory;
            }
            const raw_kl: ?[*]u8 = malloc(new_cap * @sizeOf(usize));
            if (raw_kl == null) {
                free(raw_st.?);
                free(raw_kp.?);
                return error.OutOfMemory;
            }
            const raw_val: ?[*]u8 = malloc(new_cap * @sizeOf(V));
            if (raw_val == null) {
                free(raw_st.?);
                free(raw_kp.?);
                free(raw_kl.?);
                return error.OutOfMemory;
            }

            const new_st: [*]u8 = raw_st.?;
            const new_kp: [*][*]const u8 = @ptrCast(@alignCast(raw_kp.?));
            const new_kl: [*]usize = @ptrCast(@alignCast(raw_kl.?));
            const new_val: [*]V = @ptrCast(@alignCast(raw_val.?));

            var i: usize = 0;
            while (i < new_cap) {
                new_st[i] = SLOT_EMPTY;
                i += 1;
            }

            const old_cap: usize = self.capacity;
            const old_st: ?[*]u8 = self.states;
            const old_kp: ?[*][*]const u8 = self.key_ptrs;
            const old_kl: ?[*]usize = self.key_lens;
            const old_val: ?[*]V = self.values;

            self.states = new_st;
            self.key_ptrs = new_kp;
            self.key_lens = new_kl;
            self.values = new_val;
            self.capacity = new_cap;
            self.size = 0;
            self.used_slots = 0;

            if (old_st) |ost| {
                const okp: [*][*]const u8 = old_kp.?;
                const okl: [*]usize = old_kl.?;
                const oval: [*]V = old_val.?;
                var j: usize = 0;
                while (j < old_cap) {
                    if (ost[j] == SLOT_OCCUPIED) {
                        const kslice: []const u8 = okp[j][0..okl[j]];
                        try self.put(kslice, oval[j]);
                    }
                    j += 1;
                }
                free(ost);
                const rkp: [*]u8 = @ptrCast(okp);
                free(rkp);
                const rkl: [*]u8 = @ptrCast(okl);
                free(rkl);
                const rval: [*]u8 = @ptrCast(oval);
                free(rval);
            }
        }

        pub fn put(self: *Self, key: []const u8, value: V) AllocError!void {
            if (self.capacity == 0 or (self.used_slots + 1) * 10 >= self.capacity * 7) {
                const next_cap: usize = if (self.capacity == 0) 16 else self.capacity * 2;
                try self.grow(next_cap);
            }
            const st: [*]u8 = self.states.?;
            const kp: [*][*]const u8 = self.key_ptrs.?;
            const kl: [*]usize = self.key_lens.?;
            const vals: [*]V = self.values.?;
            const mask: usize = self.capacity - 1;
            var idx: usize = @as(usize, @intCast(hash.fnv1a32(key))) & mask;
            var first_tomb: ?usize = null;

            while (true) {
                const state: u8 = st[idx];
                if (state == SLOT_EMPTY) {
                    const target: usize = first_tomb orelse idx;
                    if (st[target] == SLOT_EMPTY) {
                        self.used_slots += 1;
                    }
                    st[target] = SLOT_OCCUPIED;
                    kp[target] = key.ptr;
                    kl[target] = key.len;
                    vals[target] = value;
                    self.size += 1;
                    return;
                }
                if (state == SLOT_TOMBSTONE) {
                    if (first_tomb == null) {
                        first_tomb = idx;
                    }
                } else {
                    const cur_key: []const u8 = kp[idx][0..kl[idx]];
                    if (mem.eql(u8, cur_key, key)) {
                        vals[idx] = value;
                        return;
                    }
                }
                idx = (idx + 1) & mask;
            }
        }

        pub fn get(self: *const Self, key: []const u8) ?V {
            if (self.capacity == 0) {
                return null;
            }
            const st: [*]u8 = self.states.?;
            const kp: [*][*]const u8 = self.key_ptrs.?;
            const kl: [*]usize = self.key_lens.?;
            const vals: [*]V = self.values.?;
            const mask: usize = self.capacity - 1;
            var idx: usize = @as(usize, @intCast(hash.fnv1a32(key))) & mask;

            while (true) {
                const state: u8 = st[idx];
                if (state == SLOT_EMPTY) {
                    return null;
                }
                if (state == SLOT_OCCUPIED) {
                    const cur_key: []const u8 = kp[idx][0..kl[idx]];
                    if (mem.eql(u8, cur_key, key)) {
                        return vals[idx];
                    }
                }
                idx = (idx + 1) & mask;
            }
        }

        pub fn contains(self: *const Self, key: []const u8) bool {
            return self.get(key) != null;
        }

        pub fn remove(self: *Self, key: []const u8) bool {
            if (self.capacity == 0) {
                return false;
            }
            const st: [*]u8 = self.states.?;
            const kp: [*][*]const u8 = self.key_ptrs.?;
            const kl: [*]usize = self.key_lens.?;
            const mask: usize = self.capacity - 1;
            var idx: usize = @as(usize, @intCast(hash.fnv1a32(key))) & mask;

            while (true) {
                const state: u8 = st[idx];
                if (state == SLOT_EMPTY) {
                    return false;
                }
                if (state == SLOT_OCCUPIED) {
                    const cur_key: []const u8 = kp[idx][0..kl[idx]];
                    if (mem.eql(u8, cur_key, key)) {
                        st[idx] = SLOT_TOMBSTONE;
                        self.size -= 1;
                        return true;
                    }
                }
                idx = (idx + 1) & mask;
            }
        }
    };
}

pub fn IntHashMap(comptime K: type, comptime V: type) type {
    return struct {
        const Self = @This();

        states: ?[*]u8,
        keys: ?[*]K,
        values: ?[*]V,
        capacity: usize,
        size: usize,
        used_slots: usize,

        pub fn init() Self {
            return Self{
                .states = null,
                .keys = null,
                .values = null,
                .capacity = 0,
                .size = 0,
                .used_slots = 0,
            };
        }

        pub fn deinit(self: *Self) void {
            if (self.states) |p| {
                free(p);
            }
            if (self.keys) |p| {
                const raw: [*]u8 = @ptrCast(p);
                free(raw);
            }
            if (self.values) |p| {
                const raw: [*]u8 = @ptrCast(p);
                free(raw);
            }
            self.states = null;
            self.keys = null;
            self.values = null;
            self.capacity = 0;
            self.size = 0;
            self.used_slots = 0;
        }

        pub fn count(self: *const Self) usize {
            return self.size;
        }

        fn grow(self: *Self, new_cap: usize) AllocError!void {
            const raw_st: ?[*]u8 = malloc(new_cap);
            if (raw_st == null) {
                return error.OutOfMemory;
            }
            const raw_k: ?[*]u8 = malloc(new_cap * @sizeOf(K));
            if (raw_k == null) {
                free(raw_st.?);
                return error.OutOfMemory;
            }
            const raw_v: ?[*]u8 = malloc(new_cap * @sizeOf(V));
            if (raw_v == null) {
                free(raw_st.?);
                free(raw_k.?);
                return error.OutOfMemory;
            }

            const new_st: [*]u8 = raw_st.?;
            const new_k: [*]K = @ptrCast(@alignCast(raw_k.?));
            const new_v: [*]V = @ptrCast(@alignCast(raw_v.?));
            var i: usize = 0;
            while (i < new_cap) {
                new_st[i] = SLOT_EMPTY;
                i += 1;
            }

            const old_cap: usize = self.capacity;
            const old_st: ?[*]u8 = self.states;
            const old_k: ?[*]K = self.keys;
            const old_v: ?[*]V = self.values;

            self.states = new_st;
            self.keys = new_k;
            self.values = new_v;
            self.capacity = new_cap;
            self.size = 0;
            self.used_slots = 0;

            if (old_st) |ost| {
                const ok: [*]K = old_k.?;
                const ov: [*]V = old_v.?;
                var j: usize = 0;
                while (j < old_cap) {
                    if (ost[j] == SLOT_OCCUPIED) {
                        try self.put(ok[j], ov[j]);
                    }
                    j += 1;
                }
                free(ost);
                const rk: [*]u8 = @ptrCast(ok);
                free(rk);
                const rv: [*]u8 = @ptrCast(ov);
                free(rv);
            }
        }

        pub fn put(self: *Self, key: K, value: V) AllocError!void {
            if (self.capacity == 0 or (self.used_slots + 1) * 10 >= self.capacity * 7) {
                const next_cap: usize = if (self.capacity == 0) 16 else self.capacity * 2;
                try self.grow(next_cap);
            }
            const st: [*]u8 = self.states.?;
            const ks: [*]K = self.keys.?;
            const vs: [*]V = self.values.?;
            const mask: usize = self.capacity - 1;
            const ku: u32 = @bitCast(@as(i32, @intCast(key)));
            var idx: usize = @as(usize, @intCast(hash.hashU32(ku))) & mask;
            var first_tomb: ?usize = null;

            while (true) {
                const state: u8 = st[idx];
                if (state == SLOT_EMPTY) {
                    const target: usize = first_tomb orelse idx;
                    if (st[target] == SLOT_EMPTY) {
                        self.used_slots += 1;
                    }
                    st[target] = SLOT_OCCUPIED;
                    ks[target] = key;
                    vs[target] = value;
                    self.size += 1;
                    return;
                }
                if (state == SLOT_TOMBSTONE) {
                    if (first_tomb == null) {
                        first_tomb = idx;
                    }
                } else if (ks[idx] == key) {
                    vs[idx] = value;
                    return;
                }
                idx = (idx + 1) & mask;
            }
        }

        pub fn get(self: *const Self, key: K) ?V {
            if (self.capacity == 0) {
                return null;
            }
            const st: [*]u8 = self.states.?;
            const ks: [*]K = self.keys.?;
            const vs: [*]V = self.values.?;
            const mask: usize = self.capacity - 1;
            const ku: u32 = @bitCast(@as(i32, @intCast(key)));
            var idx: usize = @as(usize, @intCast(hash.hashU32(ku))) & mask;

            while (true) {
                const state: u8 = st[idx];
                if (state == SLOT_EMPTY) {
                    return null;
                }
                if (state == SLOT_OCCUPIED and ks[idx] == key) {
                    return vs[idx];
                }
                idx = (idx + 1) & mask;
            }
        }

        pub fn remove(self: *Self, key: K) bool {
            if (self.capacity == 0) {
                return false;
            }
            const st: [*]u8 = self.states.?;
            const ks: [*]K = self.keys.?;
            const mask: usize = self.capacity - 1;
            const ku: u32 = @bitCast(@as(i32, @intCast(key)));
            var idx: usize = @as(usize, @intCast(hash.hashU32(ku))) & mask;

            while (true) {
                const state: u8 = st[idx];
                if (state == SLOT_EMPTY) {
                    return false;
                }
                if (state == SLOT_OCCUPIED and ks[idx] == key) {
                    st[idx] = SLOT_TOMBSTONE;
                    self.size -= 1;
                    return true;
                }
                idx = (idx + 1) & mask;
            }
        }
    };
}
