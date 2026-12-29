const std = @import("../lib/std.zig");

test "std.math integer and floating-point functions" {
    try std.expectEqual(i32, 10, std.math.clamp(i32, 15, 0, 10));
    try std.expectEqual(i32, 0, std.math.clamp(i32, -5, 0, 10));
    try std.expectEqual(u32, 6, std.math.gcd(48, 18));
    try std.expectEqual(u32, 144, std.math.lcm(48, 18));
    try std.expectEqual(u32, 1024, std.math.powU32(2, 10));
    try std.expect(std.math.isPowerOfTwo(64));
    try std.expect(!std.math.isPowerOfTwo(63));
    try std.expectEqual(u32, 64, std.math.ceilPowerOfTwo(33));
    try std.expectEqual(u32, 6, std.math.log2U32(64));
    try std.expectEqual(u32, 0x23456781, std.math.rotl32(0x12345678, 4));
    try std.expectEqual(u32, 0x81234567, std.math.rotr32(0x12345678, 4));

    try std.expect(std.math.approxEqAbs(std.math.sqrt(2.0), std.math.sqrt2, 0.000001));
    try std.expect(std.math.approxEqAbs(std.math.floor(-2.3), -3.0, 0.000001));
    try std.expect(std.math.approxEqAbs(std.math.ceil(2.3), 3.0, 0.000001));
    try std.expect(std.math.approxEqAbs(std.math.round(2.6), 3.0, 0.000001));
    try std.expect(std.math.approxEqAbs(std.math.powi(2.0, -3), 0.125, 0.000001));
    try std.expect(std.math.approxEqAbs(std.math.sin(std.math.pi * 0.5), 1.0, 0.0001));
    try std.expect(std.math.approxEqAbs(std.math.cos(0.0), 1.0, 0.0001));
    try std.expect(std.math.approxEqAbs(std.math.exp(1.0), std.math.e, 0.0001));
}

test "std.sort heapSort, insertionSort, reverse, and binarySearch" {
    var arr: [8]i32 = [8]i32{ 42, -7, 19, 0, 100, 3, 19, -50 };
    try std.expect(!std.sort.isSorted(i32, arr[0..8]));

    std.sort.heapSort(i32, arr[0..8]);
    try std.expect(std.sort.isSorted(i32, arr[0..8]));
    try std.expectEqual(i32, -50, arr[0]);
    try std.expectEqual(i32, 100, arr[7]);

    const found: ?usize = std.sort.binarySearch(i32, arr[0..8], 42);
    try std.expectEqual(usize, 6, found.?);
    try std.expect(std.sort.binarySearch(i32, arr[0..8], 999) == null);
    try std.expectEqual(usize, 4, std.sort.lowerBound(i32, arr[0..8], 19));
    try std.expectEqual(usize, 6, std.sort.upperBound(i32, arr[0..8], 19));

    std.sort.reverse(i32, arr[0..8]);
    try std.expectEqual(i32, 100, arr[0]);
    std.sort.insertionSort(i32, arr[0..8]);
    try std.expect(std.sort.isSorted(i32, arr[0..8]));
}

test "std.hash fnv1a32, djb2, adler32, crc32, and hashU32" {
    // Standard IEEE 802.3 CRC-32 of "123456789" is 0xCBF43926.
    try std.expectEqual(u32, 0xCBF43926, std.hash.crc32("123456789"));
    // Standard Adler-32 of "Wikipedia" is 0x11E60398.
    try std.expectEqual(u32, 0x11E60398, std.hash.adler32("Wikipedia"));
    // Standard FNV-1a 32-bit of "foobar" is 0xBF9CF968.
    try std.expectEqual(u32, 0xBF9CF968, std.hash.fnv1a32("foobar"));
    try std.expect(std.hash.djb2("AIX 4.3") != std.hash.djb2("AIX 4.2"));
    try std.expect(std.hash.hashU32(42) != std.hash.hashU32(43));
}
