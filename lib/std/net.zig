// Native AIX 4.3 BSD TCP/IP networking (32-bit big-endian PowerPC).

const posix = @import("posix.zig");

pub const AF_INET: c_int = 2;
pub const SOCK_STREAM: c_int = 1;
pub const SOCK_DGRAM: c_int = 2;
pub const SOL_SOCKET: c_int = 0xFFFF;
pub const SO_REUSEADDR: c_int = 4;

pub const NetError = error{
    SocketFailed,
    BindFailed,
    ListenFailed,
    AcceptFailed,
    ConnectFailed,
    ReadFailed,
    WriteFailed,
    GetSockNameFailed,
};

// AIX 4.3 BSD 4.4 sockaddr_in (16 bytes, big-endian network byte order == host order).
pub const SockAddrIn = extern struct {
    sin_len: u8,
    sin_family: u8,
    sin_port: u16,
    sin_addr: u32,
    sin_zero: [8]u8,
};

extern "c" fn socket(domain: c_int, sock_type: c_int, protocol: c_int) c_int;
extern "c" fn bind(fd: c_int, addr: *const SockAddrIn, addr_len: u32) c_int;
extern "c" fn listen(fd: c_int, backlog: c_int) c_int;
extern "c" fn accept(fd: c_int, addr: ?*SockAddrIn, addr_len: ?*u32) c_int;
extern "c" fn connect(fd: c_int, addr: *const SockAddrIn, addr_len: u32) c_int;
extern "c" fn setsockopt(fd: c_int, level: c_int, optname: c_int, optval: *const c_int, optlen: u32) c_int;
extern "c" fn getsockname(fd: c_int, addr: *SockAddrIn, addr_len: *u32) c_int;

pub const Ip4Address = struct {
    addr: u32,
    port: u16,

    pub fn init(a: u8, b: u8, c: u8, d: u8, port: u16) Ip4Address {
        const w0: u32 = @intCast(a);
        const w1: u32 = @intCast(b);
        const w2: u32 = @intCast(c);
        const w3: u32 = @intCast(d);
        return Ip4Address{
            .addr = (w0 << 24) | (w1 << 16) | (w2 << 8) | w3,
            .port = port,
        };
    }

    pub fn loopback(port: u16) Ip4Address {
        return Ip4Address.init(127, 0, 0, 1, port);
    }

    pub fn toSockAddr(self: *const Ip4Address) SockAddrIn {
        return SockAddrIn{
            .sin_len = 16,
            .sin_family = 2,
            .sin_port = self.port,
            .sin_addr = self.addr,
            .sin_zero = @splat(0),
        };
    }
};

pub const TcpStream = struct {
    fd: c_int,

    pub fn connect(addr: *const Ip4Address) NetError!TcpStream {
        const fd: c_int = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            return error.SocketFailed;
        }
        const sa: SockAddrIn = addr.toSockAddr();
        if (connect(fd, &sa, 16) != 0) {
            posix.closeFd(fd);
            return error.ConnectFailed;
        }
        return TcpStream{ .fd = fd };
    }

    pub fn close(self: *TcpStream) void {
        if (self.fd >= 0) {
            posix.closeFd(self.fd);
            self.fd = -1;
        }
    }

    pub fn read(self: *const TcpStream, buf: []u8) NetError!usize {
        return posix.readFd(self.fd, buf) catch return error.ReadFailed;
    }

    pub fn writeAll(self: *const TcpStream, data: []const u8) NetError!void {
        posix.writeAll(self.fd, data) catch return error.WriteFailed;
    }
};

pub const TcpListener = struct {
    fd: c_int,

    pub fn bindAndListen(addr: *const Ip4Address, backlog: c_int) NetError!TcpListener {
        const fd: c_int = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            return error.SocketFailed;
        }
        const reuse: c_int = 1;
        _ = setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, 4);
        const sa: SockAddrIn = addr.toSockAddr();
        if (bind(fd, &sa, 16) != 0) {
            posix.closeFd(fd);
            return error.BindFailed;
        }
        if (listen(fd, backlog) != 0) {
            posix.closeFd(fd);
            return error.ListenFailed;
        }
        return TcpListener{ .fd = fd };
    }

    pub fn localPort(self: *const TcpListener) NetError!u16 {
        var sa: SockAddrIn = SockAddrIn{
            .sin_len = 0,
            .sin_family = 0,
            .sin_port = 0,
            .sin_addr = 0,
            .sin_zero = @splat(0),
        };
        var slen: u32 = 16;
        if (getsockname(self.fd, &sa, &slen) != 0) {
            return error.GetSockNameFailed;
        }
        return sa.sin_port;
    }

    pub fn acceptClient(self: *const TcpListener) NetError!TcpStream {
        const client_fd: c_int = accept(self.fd, null, null);
        if (client_fd < 0) {
            return error.AcceptFailed;
        }
        return TcpStream{ .fd = client_fd };
    }

    pub fn close(self: *TcpListener) void {
        if (self.fd >= 0) {
            posix.closeFd(self.fd);
            self.fd = -1;
        }
    }
};
