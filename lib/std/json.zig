// Streaming JSON scanner, object field parser, and serializer for AIX 4.3.

const mem = @import("mem.zig");
const fmt = @import("fmt.zig");

pub const JsonError = error{
    UnexpectedEnd,
    InvalidToken,
    InvalidString,
    InvalidNumber,
    KeyNotFound,
    NoSpaceLeft,
};

pub const TokenKind = enum {
    object_begin,
    object_end,
    array_begin,
    array_end,
    colon,
    comma,
    string,
    number,
    true_lit,
    false_lit,
    null_lit,
    eof,
};

fn isWhitespace(ch: u8) bool {
    return ch == ' ' or ch == '\t' or ch == '\n' or ch == '\r';
}

fn isDigit(ch: u8) bool {
    return ch >= '0' and ch <= '9';
}

pub const Scanner = struct {
    src: []const u8,
    pos: usize,
    token_slice: []const u8,

    pub fn init(src: []const u8) Scanner {
        return Scanner{
            .src = src,
            .pos = 0,
            .token_slice = src[0..0],
        };
    }

    fn skipWs(self: *Scanner) void {
        while (self.pos < self.src.len and isWhitespace(self.src[self.pos])) {
            self.pos += 1;
        }
    }

    pub fn currentSlice(self: *const Scanner) []const u8 {
        return self.token_slice;
    }

    pub fn nextToken(self: *Scanner) JsonError!TokenKind {
        self.skipWs();
        if (self.pos >= self.src.len) {
            self.token_slice = self.src[self.pos..self.pos];
            return TokenKind.eof;
        }
        const start: usize = self.pos;
        const ch: u8 = self.src[self.pos];

        if (ch == '{') {
            self.pos += 1;
            self.token_slice = self.src[start..self.pos];
            return TokenKind.object_begin;
        }
        if (ch == '}') {
            self.pos += 1;
            self.token_slice = self.src[start..self.pos];
            return TokenKind.object_end;
        }
        if (ch == '[') {
            self.pos += 1;
            self.token_slice = self.src[start..self.pos];
            return TokenKind.array_begin;
        }
        if (ch == ']') {
            self.pos += 1;
            self.token_slice = self.src[start..self.pos];
            return TokenKind.array_end;
        }
        if (ch == ':') {
            self.pos += 1;
            self.token_slice = self.src[start..self.pos];
            return TokenKind.colon;
        }
        if (ch == ',') {
            self.pos += 1;
            self.token_slice = self.src[start..self.pos];
            return TokenKind.comma;
        }
        if (ch == '"') {
            self.pos += 1;
            const str_start: usize = self.pos;
            while (self.pos < self.src.len) {
                const c: u8 = self.src[self.pos];
                if (c == '\\') {
                    self.pos += 2;
                    continue;
                }
                if (c == '"') {
                    self.token_slice = self.src[str_start..self.pos];
                    self.pos += 1;
                    return TokenKind.string;
                }
                self.pos += 1;
            }
            return error.InvalidString;
        }
        if (ch == '-' or isDigit(ch)) {
            if (ch == '-') {
                self.pos += 1;
            }
            while (self.pos < self.src.len and (isDigit(self.src[self.pos]) or self.src[self.pos] == '.')) {
                self.pos += 1;
            }
            self.token_slice = self.src[start..self.pos];
            return TokenKind.number;
        }
        if (self.pos + 4 <= self.src.len and mem.eql(u8, self.src[self.pos .. self.pos + 4], "true")) {
            self.token_slice = self.src[self.pos .. self.pos + 4];
            self.pos += 4;
            return TokenKind.true_lit;
        }
        if (self.pos + 5 <= self.src.len and mem.eql(u8, self.src[self.pos .. self.pos + 5], "false")) {
            self.token_slice = self.src[self.pos .. self.pos + 5];
            self.pos += 5;
            return TokenKind.false_lit;
        }
        if (self.pos + 4 <= self.src.len and mem.eql(u8, self.src[self.pos .. self.pos + 4], "null")) {
            self.token_slice = self.src[self.pos .. self.pos + 4];
            self.pos += 4;
            return TokenKind.null_lit;
        }
        return error.InvalidToken;
    }
};

pub fn findObjectFieldRaw(src: []const u8, key: []const u8) JsonError![]const u8 {
    var sc: Scanner = Scanner.init(src);
    const first: TokenKind = try sc.nextToken();
    if (first != TokenKind.object_begin) {
        return error.InvalidToken;
    }
    var depth: usize = 1;
    while (depth > 0) {
        const tok: TokenKind = try sc.nextToken();
        if (tok == TokenKind.eof) {
            return error.UnexpectedEnd;
        }
        if (tok == TokenKind.object_end) {
            depth -= 1;
            continue;
        }
        if (tok == TokenKind.object_begin or tok == TokenKind.array_begin) {
            depth += 1;
            continue;
        }
        if (tok == TokenKind.array_end) {
            depth -= 1;
            continue;
        }
        if (depth == 1 and tok == TokenKind.string) {
            const kslice: []const u8 = sc.currentSlice();
            const colon_tok: TokenKind = try sc.nextToken();
            if (colon_tok != TokenKind.colon) {
                return error.InvalidToken;
            }
            const val_tok: TokenKind = try sc.nextToken();
            if (mem.eql(u8, kslice, key)) {
                return sc.currentSlice();
            }
            if (val_tok == TokenKind.object_begin or val_tok == TokenKind.array_begin) {
                depth += 1;
            }
        }
    }
    return error.KeyNotFound;
}

pub fn parseIntField(src: []const u8, key: []const u8) JsonError!i64 {
    const raw: []const u8 = try findObjectFieldRaw(src, key);
    return fmt.parseInt64(raw, 10) catch return error.InvalidNumber;
}

pub fn parseBoolField(src: []const u8, key: []const u8) JsonError!bool {
    const raw: []const u8 = try findObjectFieldRaw(src, key);
    if (mem.eql(u8, raw, "true")) {
        return true;
    }
    if (mem.eql(u8, raw, "false")) {
        return false;
    }
    return error.InvalidToken;
}

pub const JsonWriter = struct {
    writer: fmt.BufWriter,
    need_comma: bool,

    pub fn init(buffer: []u8) JsonWriter {
        return JsonWriter{
            .writer = fmt.BufWriter.init(buffer),
            .need_comma = false,
        };
    }

    pub fn written(self: *const JsonWriter) []const u8 {
        return self.writer.written();
    }

    fn maybeComma(self: *JsonWriter) JsonError!void {
        if (self.need_comma) {
            self.writer.writeByte(',') catch return error.NoSpaceLeft;
        }
    }

    pub fn beginObject(self: *JsonWriter) JsonError!void {
        try self.maybeComma();
        self.writer.writeByte('{') catch return error.NoSpaceLeft;
        self.need_comma = false;
    }

    pub fn endObject(self: *JsonWriter) JsonError!void {
        self.writer.writeByte('}') catch return error.NoSpaceLeft;
        self.need_comma = true;
    }

    pub fn writeFieldKey(self: *JsonWriter, key: []const u8) JsonError!void {
        try self.maybeComma();
        self.writer.writeByte('"') catch return error.NoSpaceLeft;
        self.writer.writeAll(key) catch return error.NoSpaceLeft;
        self.writer.writeAll("\":") catch return error.NoSpaceLeft;
        self.need_comma = false;
    }

    pub fn writeString(self: *JsonWriter, s: []const u8) JsonError!void {
        try self.maybeComma();
        self.writer.writeByte('"') catch return error.NoSpaceLeft;
        self.writer.writeAll(s) catch return error.NoSpaceLeft;
        self.writer.writeByte('"') catch return error.NoSpaceLeft;
        self.need_comma = true;
    }

    pub fn writeInt(self: *JsonWriter, value: i64) JsonError!void {
        try self.maybeComma();
        self.writer.writeInt(value, 10, false) catch return error.NoSpaceLeft;
        self.need_comma = true;
    }

    pub fn writeBool(self: *JsonWriter, value: bool) JsonError!void {
        try self.maybeComma();
        if (value) {
            self.writer.writeAll("true") catch return error.NoSpaceLeft;
        } else {
            self.writer.writeAll("false") catch return error.NoSpaceLeft;
        }
        self.need_comma = true;
    }
};
