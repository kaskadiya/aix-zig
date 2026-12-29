const IoError = error{ ReadFailed };
const ParseError = error{ BadSyntax };
const AppError = IoError || ParseError;

fn may_fail(flag: i32) AppError!i32 {
    if (flag == 1) return error.ReadFailed;
    if (flag == 2) return error.BadSyntax;
    return 20;
}

fn find_val(present: bool) ?i32 {
    if (present) return 15;
    return null;
}

fn run_check(flag: i32, present: bool) i32 {
    const a: i32 = may_fail(flag) catch return 7;
    const b: i32 = find_val(present) orelse return 9;
    return a + b;
}

pub fn main() i32 {
    const r1: i32 = run_check(0, true);  // 20 + 15 = 35
    const r2: i32 = run_check(1, true);  // 7
    const r3: i32 = run_check(0, false); // 9
    return r1 + r2 + r3; // 51
}
