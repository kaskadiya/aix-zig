// Native build.zig build system library for Zig 0.17.1 on AIX 4.3.

const mem = @import("mem.zig");
const fmt = @import("fmt.zig");
const fs = @import("fs.zig");
const process = @import("process.zig");

pub const OptimizeMode = enum {
    Debug,
    ReleaseSafe,
    ReleaseFast,
    ReleaseSmall,
};

pub const ArtifactKind = enum {
    exe,
    obj,
    lib,
    test_runner,
};

pub const CompileStep = struct {
    kind: ArtifactKind,
    name: []const u8,
    root_source_file: []const u8,
    optimize: OptimizeMode,
    installed: bool,
    link_libs: [8][]const u8,
    link_lib_count: usize,
    lib_paths: [8][]const u8,
    lib_path_count: usize,

    pub fn linkSystemLibrary(self: *CompileStep, lib_name: []const u8) void {
        if (self.link_lib_count < 8) {
            self.link_libs[self.link_lib_count] = lib_name;
            self.link_lib_count += 1;
        }
    }

    pub fn addLibraryPath(self: *CompileStep, dir_path: []const u8) void {
        if (self.lib_path_count < 8) {
            self.lib_paths[self.lib_path_count] = dir_path;
            self.lib_path_count += 1;
        }
    }
};

pub const RunStep = struct {
    artifact_index: usize,
    args: [8][]const u8,
    arg_count: usize,

    pub fn addArg(self: *RunStep, arg: []const u8) void {
        if (self.arg_count < 8) {
            self.args[self.arg_count] = arg;
            self.arg_count += 1;
        }
    }
};

pub const Step = struct {
    name: []const u8,
    description: []const u8,
    artifact_index: i32,
    run_index: i32,
};

fn optimizeFlag(mode: OptimizeMode) []const u8 {
    return switch (mode) {
        .Debug => "-ODebug",
        .ReleaseSafe => "-OReleaseSafe",
        .ReleaseFast => "-OReleaseFast",
        .ReleaseSmall => "-OReleaseSmall",
    };
}

fn makeNullTerminated(buf: []u8, src: []const u8) [*:0]const u8 {
    const n: usize = if (src.len + 1 < buf.len) src.len else buf.len - 1;
    var i: usize = 0;
    while (i < n) {
        buf[i] = src[i];
        i += 1;
    }
    buf[n] = 0;
    return @ptrCast(buf.ptr);
}

pub const Builder = struct {
    compiler_path: []const u8,
    install_prefix: []const u8,
    optimize: OptimizeMode,
    requested_step: []const u8,
    zig_lib_dir: []const u8,
    artifacts: [16]CompileStep,
    artifact_count: usize,
    runs: [16]RunStep,
    run_count: usize,
    steps: [16]Step,
    step_count: usize,

    pub fn init(compiler_path: []const u8,
                install_prefix: []const u8,
                optimize: OptimizeMode,
                requested_step: []const u8,
                zig_lib_dir: []const u8) Builder {
        var b: Builder = undefined;
        b.compiler_path = compiler_path;
        b.install_prefix = install_prefix;
        b.optimize = optimize;
        b.requested_step = requested_step;
        b.zig_lib_dir = zig_lib_dir;
        b.artifact_count = 0;
        b.run_count = 0;
        b.step_count = 0;
        return b;
    }

    pub fn standardOptimizeOption(self: *const Builder) OptimizeMode {
        return self.optimize;
    }

    fn addArtifact(self: *Builder,
                   kind: ArtifactKind,
                   name: []const u8,
                   root_source_file: []const u8,
                   optimize: OptimizeMode) *CompileStep {
        const idx: usize = self.artifact_count;
        self.artifact_count += 1;
        self.artifacts[idx].kind = kind;
        self.artifacts[idx].name = name;
        self.artifacts[idx].root_source_file = root_source_file;
        self.artifacts[idx].optimize = optimize;
        self.artifacts[idx].installed = false;
        self.artifacts[idx].link_lib_count = 0;
        self.artifacts[idx].lib_path_count = 0;
        return &self.artifacts[idx];
    }

    pub fn addExecutable(self: *Builder, name: []const u8, root_source_file: []const u8, optimize: OptimizeMode) *CompileStep {
        return self.addArtifact(ArtifactKind.exe, name, root_source_file, optimize);
    }

    pub fn addObject(self: *Builder, name: []const u8, root_source_file: []const u8, optimize: OptimizeMode) *CompileStep {
        return self.addArtifact(ArtifactKind.obj, name, root_source_file, optimize);
    }

    pub fn addStaticLibrary(self: *Builder, name: []const u8, root_source_file: []const u8, optimize: OptimizeMode) *CompileStep {
        return self.addArtifact(ArtifactKind.lib, name, root_source_file, optimize);
    }

    pub fn addTest(self: *Builder, name: []const u8, root_source_file: []const u8, optimize: OptimizeMode) *CompileStep {
        return self.addArtifact(ArtifactKind.test_runner, name, root_source_file, optimize);
    }

    pub fn installArtifact(self: *Builder, art: *CompileStep) void {
        _ = self;
        art.installed = true;
    }

    fn findArtifactIndex(self: *const Builder, art: *const CompileStep) usize {
        var i: usize = 0;
        while (i < self.artifact_count) {
            if (@intFromPtr(&self.artifacts[i]) == @intFromPtr(art)) {
                return i;
            }
            i += 1;
        }
        return 0;
    }

    pub fn addRunArtifact(self: *Builder, art: *const CompileStep) *RunStep {
        const idx: usize = self.run_count;
        self.run_count += 1;
        self.runs[idx].artifact_index = self.findArtifactIndex(art);
        self.runs[idx].arg_count = 0;
        return &self.runs[idx];
    }

    pub fn step(self: *Builder, name: []const u8, description: []const u8) *Step {
        const idx: usize = self.step_count;
        self.step_count += 1;
        self.steps[idx].name = name;
        self.steps[idx].description = description;
        self.steps[idx].artifact_index = -1;
        self.steps[idx].run_index = -1;
        return &self.steps[idx];
    }

    pub fn stepDependOnArtifact(self: *Builder, st: *Step, art: *const CompileStep) void {
        st.artifact_index = @intCast(self.findArtifactIndex(art));
    }

    pub fn stepDependOnRun(self: *Builder, st: *Step, run_step: *const RunStep) void {
        var i: usize = 0;
        while (i < self.run_count) {
            if (@intFromPtr(&self.runs[i]) == @intFromPtr(run_step)) {
                st.run_index = @intCast(i);
                return;
            }
            i += 1;
        }
    }

    fn ensureInstallDirs(self: *const Builder) void {
        var pbuf: [256]u8 = @splat(0);
        const root_c: [*:0]const u8 = makeNullTerminated(pbuf[0..256], self.install_prefix);
        fs.makeDir(root_c) catch {};

        var bbuf: [256]u8 = @splat(0);
        var bw: fmt.BufWriter = fmt.BufWriter.init(bbuf[0..255]);
        bw.writeAll(self.install_prefix) catch {};
        bw.writeAll("/bin") catch {};
        bbuf[bw.pos] = 0;
        const bin_c: [*:0]const u8 = @ptrCast(&bbuf[0]);
        fs.makeDir(bin_c) catch {};

        var lbuf: [256]u8 = @splat(0);
        var lw: fmt.BufWriter = fmt.BufWriter.init(lbuf[0..255]);
        lw.writeAll(self.install_prefix) catch {};
        lw.writeAll("/lib") catch {};
        lbuf[lw.pos] = 0;
        const lib_c: [*:0]const u8 = @ptrCast(&lbuf[0]);
        fs.makeDir(lib_c) catch {};
    }

    fn formatArtifactOutputPath(self: *const Builder, art: *const CompileStep, out_buf: []u8) []const u8 {
        var w: fmt.BufWriter = fmt.BufWriter.init(out_buf);
        w.writeAll(self.install_prefix) catch {};
        switch (art.kind) {
            .exe => {
                w.writeAll("/bin/") catch {};
                w.writeAll(art.name) catch {};
            },
            .test_runner => {
                w.writeAll("/bin/") catch {};
                w.writeAll(art.name) catch {};
            },
            .obj => {
                w.writeAll("/lib/") catch {};
                w.writeAll(art.name) catch {};
                w.writeAll(".o") catch {};
            },
            .lib => {
                w.writeAll("/lib/lib") catch {};
                w.writeAll(art.name) catch {};
                w.writeAll(".a") catch {};
            },
        }
        return w.written();
    }

    fn buildSingleArtifact(self: *const Builder, art: *const CompileStep) i32 {
        self.ensureInstallDirs();

        var out_buf: [256]u8 = @splat(0);
        const out_path: []const u8 = self.formatArtifactOutputPath(art, out_buf[0..255]);

        var cmd_buf: [1024]u8 = @splat(0);
        var cw: fmt.BufWriter = fmt.BufWriter.init(cmd_buf[0..1023]);
        cw.writeAll(self.compiler_path) catch return 1;
        switch (art.kind) {
            .exe => { cw.writeAll(" build-exe ") catch return 1; },
            .obj => { cw.writeAll(" build-obj ") catch return 1; },
            .lib => { cw.writeAll(" build-lib ") catch return 1; },
            .test_runner => { cw.writeAll(" test ") catch return 1; },
        }
        cw.writeAll(optimizeFlag(art.optimize)) catch return 1;
        if (self.zig_lib_dir.len > 0) {
            cw.writeAll(" --zig-lib-dir ") catch return 1;
            cw.writeAll(self.zig_lib_dir) catch return 1;
        }
        if (art.kind != ArtifactKind.test_runner) {
            cw.writeAll(" -o ") catch return 1;
            cw.writeAll(out_path) catch return 1;
        }
        var lp: usize = 0;
        while (lp < art.lib_path_count) {
            cw.writeAll(" -L") catch return 1;
            cw.writeAll(art.lib_paths[lp]) catch return 1;
            lp += 1;
        }
        var ll: usize = 0;
        while (ll < art.link_lib_count) {
            cw.writeAll(" -l") catch return 1;
            cw.writeAll(art.link_libs[ll]) catch return 1;
            ll += 1;
        }
        cw.writeByte(' ') catch return 1;
        cw.writeAll(art.root_source_file) catch return 1;
        cmd_buf[cw.pos] = 0;

        const cmd_c: [*:0]const u8 = @ptrCast(&cmd_buf[0]);
        const rc: c_int = process.runShellCommand(cmd_c) catch return 1;
        return rc;
    }

    fn executeRunStep(self: *const Builder, run_step: *const RunStep) i32 {
        const art: *const CompileStep = &self.artifacts[run_step.artifact_index];
        const build_rc: i32 = self.buildSingleArtifact(art);
        if (build_rc != 0) {
            return build_rc;
        }
        var out_buf: [256]u8 = @splat(0);
        const out_path: []const u8 = self.formatArtifactOutputPath(art, out_buf[0..255]);

        var cmd_buf: [1024]u8 = @splat(0);
        var cw: fmt.BufWriter = fmt.BufWriter.init(cmd_buf[0..1023]);
        cw.writeAll(out_path) catch return 1;
        var a: usize = 0;
        while (a < run_step.arg_count) {
            cw.writeByte(' ') catch return 1;
            cw.writeAll(run_step.args[a]) catch return 1;
            a += 1;
        }
        cmd_buf[cw.pos] = 0;
        const cmd_c: [*:0]const u8 = @ptrCast(&cmd_buf[0]);
        const rc: c_int = process.runShellCommand(cmd_c) catch return 1;
        return rc;
    }

    pub fn execute(self: *const Builder) i32 {
        if (mem.eql(u8, self.requested_step, "install")) {
            var i: usize = 0;
            while (i < self.artifact_count) {
                if (self.artifacts[i].installed) {
                    const rc: i32 = self.buildSingleArtifact(&self.artifacts[i]);
                    if (rc != 0) {
                        return rc;
                    }
                }
                i += 1;
            }
            return 0;
        }

        var s: usize = 0;
        while (s < self.step_count) {
            if (mem.eql(u8, self.steps[s].name, self.requested_step)) {
                if (self.steps[s].run_index >= 0) {
                    const ridx: usize = @intCast(self.steps[s].run_index);
                    return self.executeRunStep(&self.runs[ridx]);
                }
                if (self.steps[s].artifact_index >= 0) {
                    const aidx: usize = @intCast(self.steps[s].artifact_index);
                    return self.buildSingleArtifact(&self.artifacts[aidx]);
                }
                return 0;
            }
            s += 1;
        }
        return 1;
    }
};
