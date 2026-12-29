const std = @import("std");

pub fn build(b: *std.Build.Builder) void {
    const optimize: std.Build.OptimizeMode = b.standardOptimizeOption();

    const exe: *std.Build.CompileStep = b.addExecutable(
        "hello_build",
        "tests/build_sample/main.zig",
        optimize,
    );
    b.installArtifact(exe);

    const lib: *std.Build.CompileStep = b.addStaticLibrary(
        "hello_lib",
        "tests/build_sample/main.zig",
        optimize,
    );
    b.installArtifact(lib);

    const run_cmd: *std.Build.RunStep = b.addRunArtifact(exe);
    const run_step: *std.Build.Step = b.step("run", "Run the sample executable");
    b.stepDependOnRun(run_step, run_cmd);

    const unit_tests: *std.Build.CompileStep = b.addTest(
        "hello_tests",
        "tests/build_sample/main.zig",
        optimize,
    );
    const test_step: *std.Build.Step = b.step("test", "Run sample unit tests");
    b.stepDependOnArtifact(test_step, unit_tests);
}
