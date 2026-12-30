// Regression test covering all 9 issues in issues/issue1.md.
const std = @import("std");
const helper = @import("test_issue1_mod.zig");

// Issue #2: Global slice constant in .data[RW]
const VERSION_STRING: []const u8 = "aix-zig-issue1";

// Issue #5: const identifiers for array lengths (same-file and cross-module)
pub const MAX_TERMS: usize = 8;

const QueryTerm = struct {
    len: usize,
    negated: bool,
};

const ParsedQuery = struct {
    terms: [MAX_TERMS]QueryTerm,
    term_count: usize,
};

// Issue #1: Large struct (> 512 bytes) returned directly as an anonymous/typed struct literal
const Configuration = struct {
    filter_mode: bool,
    exact_default: bool,
    case_mode: helper.CaseMode,
    limit: i32,
    scratch: [600]u8,
};

fn defaultConfiguration() Configuration {
    return Configuration{
        .filter_mode = false,
        .exact_default = false,
        .case_mode = helper.CaseMode.smart,
        .limit = 42,
        .scratch = @splat(0),
    };
}

// Issue #6: Field access on struct-returning function call
const EvalResult = struct {
    matched: bool,
    score: i32,
};

fn makeEval(m: bool, s: i32) EvalResult {
    return EvalResult{ .matched = m, .score = s };
}

// Issue #7: Struct-scoped static function called unqualified inside a method
const CandidateTable = struct {
    first: i32,
    second: i32,

    fn comesBefore(a: i32, b: i32) bool {
        return a < b;
    }

    pub fn isOrdered(self: *const CandidateTable) bool {
        return comesBefore(self.first, self.second);
    }
};

// Issue #3: Fuzzy subsequence filter path (verified under -ODebug and -OReleaseSmall)
fn toLowerAscii(c: u8) u8 {
    if (c >= 'A' and c <= 'Z') {
        return c + 32;
    }
    return c;
}

fn fuzzyMatch(haystack: []const u8, needle: []const u8, exact: bool) bool {
    if (needle.len == 0) {
        return true;
    }
    if (exact) {
        return std.mem.indexOf(u8, haystack, needle) != null;
    }
    var ni: usize = 0;
    var hi: usize = 0;
    while (hi < haystack.len and ni < needle.len) {
        if (toLowerAscii(haystack[hi]) == toLowerAscii(needle[ni])) {
            ni += 1;
        }
        hi += 1;
    }
    return ni == needle.len;
}

pub fn main() i32 {
    // #1: Direct return of large struct literal
    const cfg: Configuration = defaultConfiguration();
    if (cfg.filter_mode) return 1;
    if (cfg.exact_default) return 2;
    if (cfg.case_mode != helper.CaseMode.smart) return 3;
    if (cfg.limit != 42) return 4;
    if (cfg.scratch[0] != 0 or cfg.scratch[599] != 0) return 5;

    // #2 & #8: Global slice constant + @import("std") with dead-function elimination
    if (VERSION_STRING.len != 14) return 6;
    if (!std.mem.eql(u8, VERSION_STRING, "aix-zig-issue1")) return 7;

    // #3: Fuzzy filter matching
    if (!fuzzyMatch("fuzzy_matcher", "fm", cfg.exact_default)) return 8;
    if (!fuzzyMatch("Fuzzy_Matcher", "FM", cfg.exact_default)) return 9;
    if (fuzzyMatch("hello_world", "fm", cfg.exact_default)) return 10;
    if (!fuzzyMatch("anything", "", cfg.exact_default)) return 11;

    // #4: Large @splat(0) array (8192 bytes) without branch-range overflow
    var big_buf: [8192]u8 = @splat(0);
    big_buf[4096] = 7;
    if (big_buf[0] != 0 or big_buf[4096] != 7 or big_buf[8191] != 0) return 12;

    // #5: Cross-module const array length
    var ext_buf: [helper.EXT_BUF_LEN]u8 = @splat(0);
    if (ext_buf.len != 32 or ext_buf[31] != 0) return 13;

    // #6: Rvalue struct literal assignment into indexed array + field access on call
    var parsed: ParsedQuery = ParsedQuery{
        .terms = undefined,
        .term_count = 0,
    };
    parsed.terms[parsed.term_count] = QueryTerm{ .len = 5, .negated = false };
    parsed.term_count += 1;
    if (parsed.terms[0].len != 5 or parsed.terms[0].negated) return 14;
    if (!makeEval(true, 19).matched) return 15;
    if (makeEval(true, 19).score != 19) return 16;

    // #7: Struct-scoped static helper called unqualified inside method
    const tbl: CandidateTable = CandidateTable{ .first = 3, .second = 9 };
    if (!tbl.isOrdered()) return 17;

    // #9: Cross-module pub extern "c" + @ptrCast(&slice[offset])
    const target: []const u8 = "zig";
    if (helper.memcmp(@ptrCast(&VERSION_STRING[4]), @ptrCast(&target[0]), 3) != 0) return 18;

    return 91;
}
