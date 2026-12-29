// In-place sorting and binary search algorithms for Zig 0.17.1 on AIX 4.3.

pub fn isSorted(comptime T: type, items: []const T) bool {
    if (items.len < 2) {
        return true;
    }
    var i: usize = 1;
    while (i < items.len) {
        if (items[i] < items[i - 1]) {
            return false;
        }
        i += 1;
    }
    return true;
}

pub fn reverse(comptime T: type, items: []T) void {
    if (items.len < 2) {
        return;
    }
    var lo: usize = 0;
    var hi: usize = items.len - 1;
    while (lo < hi) {
        const tmp: T = items[lo];
        items[lo] = items[hi];
        items[hi] = tmp;
        lo += 1;
        hi -= 1;
    }
}

pub fn insertionSort(comptime T: type, items: []T) void {
    if (items.len < 2) {
        return;
    }
    var i: usize = 1;
    while (i < items.len) {
        const key: T = items[i];
        var j: usize = i;
        while (j > 0 and items[j - 1] > key) {
            items[j] = items[j - 1];
            j -= 1;
        }
        items[j] = key;
        i += 1;
    }
}

fn siftDown(comptime T: type, items: []T, start: usize, end_idx: usize) void {
    var root: usize = start;
    while (root * 2 + 1 < end_idx) {
        const left: usize = root * 2 + 1;
        var swap_idx: usize = root;
        if (items[swap_idx] < items[left]) {
            swap_idx = left;
        }
        if (left + 1 < end_idx and items[swap_idx] < items[left + 1]) {
            swap_idx = left + 1;
        }
        if (swap_idx == root) {
            return;
        }
        const tmp: T = items[root];
        items[root] = items[swap_idx];
        items[swap_idx] = tmp;
        root = swap_idx;
    }
}

pub fn heapSort(comptime T: type, items: []T) void {
    if (items.len < 2) {
        return;
    }
    var start: usize = items.len / 2;
    while (start > 0) {
        start -= 1;
        siftDown(T, items, start, items.len);
    }
    var end_idx: usize = items.len;
    while (end_idx > 1) {
        end_idx -= 1;
        const tmp: T = items[0];
        items[0] = items[end_idx];
        items[end_idx] = tmp;
        siftDown(T, items, 0, end_idx);
    }
}

pub fn binarySearch(comptime T: type, items: []const T, target: T) ?usize {
    var lo: usize = 0;
    var hi: usize = items.len;
    while (lo < hi) {
        const mid: usize = lo + (hi - lo) / 2;
        if (items[mid] == target) {
            return mid;
        }
        if (items[mid] < target) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return null;
}

pub fn lowerBound(comptime T: type, items: []const T, target: T) usize {
    var lo: usize = 0;
    var hi: usize = items.len;
    while (lo < hi) {
        const mid: usize = lo + (hi - lo) / 2;
        if (items[mid] < target) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

pub fn upperBound(comptime T: type, items: []const T, target: T) usize {
    var lo: usize = 0;
    var hi: usize = items.len;
    while (lo < hi) {
        const mid: usize = lo + (hi - lo) / 2;
        if (items[mid] <= target) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}
