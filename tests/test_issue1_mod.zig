// Helper module for tests/test_issue1_fixes.zig.

pub const EXT_BUF_LEN: usize = 32;

pub const CaseMode = enum {
    smart,
    sensitive,
    insensitive,
};

pub extern "c" fn memcmp(a: [*]const u8, b: [*]const u8, n: usize) c_int;
