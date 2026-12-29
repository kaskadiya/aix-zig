// Heap and arena memory allocators for Zig 0.17.1 on AIX 4.3.

extern "c" fn malloc(size: usize) ?[*]u8;
extern "c" fn free(ptr: [*]u8) void;

pub const AllocError = error{
    OutOfMemory,
};

pub fn alignForward(addr: usize, alignment: usize) usize {
    if (alignment <= 1) {
        return addr;
    }
    const mask: usize = alignment - 1;
    return (addr + mask) & ~mask;
}

pub fn cAllocBytes(count: usize) AllocError![]u8 {
    const req: usize = if (count == 0) 1 else count;
    const raw: ?[*]u8 = malloc(req);
    if (raw) |ptr| {
        return ptr[0..count];
    }
    return error.OutOfMemory;
}

pub fn cFreeBytes(slice: []u8) void {
    free(slice.ptr);
}

pub const FixedBufferAllocator = struct {
    buffer: []u8,
    end_index: usize,

    pub fn init(buffer: []u8) FixedBufferAllocator {
        return FixedBufferAllocator{
            .buffer = buffer,
            .end_index = 0,
        };
    }

    pub fn reset(self: *FixedBufferAllocator) void {
        self.end_index = 0;
    }

    pub fn usedBytes(self: *const FixedBufferAllocator) usize {
        return self.end_index;
    }

    pub fn remainingBytes(self: *const FixedBufferAllocator) usize {
        return self.buffer.len - self.end_index;
    }

    pub fn allocBytes(self: *FixedBufferAllocator, count: usize, alignment: usize) AllocError![]u8 {
        const aligned: usize = alignForward(self.end_index, alignment);
        if (aligned + count > self.buffer.len) {
            return error.OutOfMemory;
        }
        const out: []u8 = self.buffer[aligned .. aligned + count];
        self.end_index = aligned + count;
        return out;
    }
};

const ArenaBlock = struct {
    next: ?*ArenaBlock,
    data: [*]u8,
    capacity: usize,
    used: usize,
};

pub const ArenaAllocator = struct {
    head: ?*ArenaBlock,
    default_chunk_size: usize,

    pub fn init(default_chunk_size: usize) ArenaAllocator {
        const sz: usize = if (default_chunk_size < 64) 64 else default_chunk_size;
        return ArenaAllocator{
            .head = null,
            .default_chunk_size = sz,
        };
    }

    pub fn deinit(self: *ArenaAllocator) void {
        var cur: ?*ArenaBlock = self.head;
        while (cur) |blk| {
            const next_blk: ?*ArenaBlock = blk.next;
            free(blk.data);
            const raw_blk: [*]u8 = @ptrCast(blk);
            free(raw_blk);
            cur = next_blk;
        }
        self.head = null;
    }

    pub fn reset(self: *ArenaAllocator) void {
        self.deinit();
    }

    pub fn allocBytes(self: *ArenaAllocator, count: usize, alignment: usize) AllocError![]u8 {
        if (self.head) |blk| {
            const aligned: usize = alignForward(blk.used, alignment);
            if (aligned + count <= blk.capacity) {
                const start: usize = aligned;
                blk.used = start + count;
                return blk.data[start .. start + count];
            }
        }

        const needed: usize = count + alignment;
        const cap: usize = if (needed > self.default_chunk_size) needed else self.default_chunk_size;
        const raw_hdr: ?[*]u8 = malloc(@sizeOf(ArenaBlock));
        if (raw_hdr == null) {
            return error.OutOfMemory;
        }
        const raw_data: ?[*]u8 = malloc(cap);
        if (raw_data == null) {
            free(raw_hdr.?);
            return error.OutOfMemory;
        }

        const hdr: *ArenaBlock = @ptrCast(@alignCast(raw_hdr.?));
        hdr.next = self.head;
        hdr.data = raw_data.?;
        hdr.capacity = cap;
        hdr.used = count;
        self.head = hdr;
        return hdr.data[0..count];
    }
};
