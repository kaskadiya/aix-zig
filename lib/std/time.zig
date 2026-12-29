// Wall-clock timestamps, sleep, and elapsed timers for Zig 0.17.1 on AIX 4.3.

pub const TimeVal = extern struct {
    tv_sec: i32,
    tv_usec: i32,
};

extern "c" fn time(tloc: ?*i32) i32;
extern "c" fn gettimeofday(tv: *TimeVal, tz: ?*u8) c_int;
extern "c" fn sleep(seconds: u32) u32;
extern "c" fn usleep(usec: u32) c_int;

pub const us_per_ms: i64 = 1000;
pub const us_per_s: i64 = 1000000;
pub const ms_per_s: i64 = 1000;

pub fn timestamp() i64 {
    const sec: i32 = time(null);
    return @intCast(sec);
}

pub fn microTimestamp() i64 {
    var tv: TimeVal = TimeVal{ .tv_sec = 0, .tv_usec = 0 };
    _ = gettimeofday(&tv, null);
    const sec64: i64 = @intCast(tv.tv_sec);
    const usec64: i64 = @intCast(tv.tv_usec);
    return sec64 * 1000000 + usec64;
}

pub fn milliTimestamp() i64 {
    return microTimestamp() / 1000;
}

pub fn sleepSeconds(seconds: u32) void {
    _ = sleep(seconds);
}

pub fn sleepMicros(usec: u32) void {
    _ = usleep(usec);
}

pub const Timer = struct {
    started_us: i64,

    pub fn start() Timer {
        return Timer{
            .started_us = microTimestamp(),
        };
    }

    pub fn readMicros(self: *const Timer) i64 {
        const now: i64 = microTimestamp();
        if (now < self.started_us) {
            return 0;
        }
        return now - self.started_us;
    }

    pub fn lapMicros(self: *Timer) i64 {
        const now: i64 = microTimestamp();
        const diff: i64 = if (now < self.started_us) 0 else now - self.started_us;
        self.started_us = now;
        return diff;
    }

    pub fn reset(self: *Timer) void {
        self.started_us = microTimestamp();
    }
};
