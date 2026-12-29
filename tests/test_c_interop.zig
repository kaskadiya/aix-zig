extern "c" fn puts(str: [*:0]const u8) c_int;

pub fn main() void {
    _ = puts("Hello from Zig 0.17.1 on AIX 4.3!");
}
