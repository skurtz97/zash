#!/usr/bin/env lua
-- The build of zash: ./build.lua [NAME=value ...] [TARGET ...]
--
-- `./build.lua` alone builds everything a user runs; `./build.lua help` lists
-- the targets and the options.  Needs Lua 5.4 or later, and Ninja.  A target
-- is a file or a task:
--
--   file  Ninja makes it, with the commands this program writes to
--         build/build.ninja, and rebuilds only what changed: clang tells
--         it which headers each object used.
--   task  a Lua function, run when the files it needs are up to date.

-- ---- helpers ---------------------------------------------------------------

local function die(message)
    io.stderr:write("build.lua: ", message, "\n")
    os.exit(1)
end

local function capture(command)
    local pipe <close> = assert(io.popen(command))
    return (pipe:read("a"):gsub("%s+$", ""))
end

local function try(command)
    io.stdout:flush()
    return (os.execute(command))
end

-- Say what is run, run it, and tell whether it worked.
local function attempt(command)
    print(command)
    return try(command)
end

local function run(command)
    if not attempt(command) then die("that command failed") end
end

local function have(command)
    return try("command -v " .. command .. " >/dev/null 2>&1")
end

local function read(path)
    local file <close> = io.open(path)
    return file and file:read("a")
end

-- A file that would not change keeps its time.
local function write(path, text)
    if read(path) == text then return end
    local file <close> = assert(io.open(path, "w"))
    assert(file:write(text))
end

-- One argument for the shell.
local function q(text) return "'" .. text:gsub("'", "'\\''") .. "'" end

local function glob(patterns)
    local list = {}
    for name in capture("LC_ALL=C ls -d " .. patterns):gmatch("[^\n]+") do
        list[#list + 1] = name
    end
    return list
end

local function map(list, fn)
    local out = {}
    for i, item in ipairs(list) do out[i] = fn(item) end
    return out
end

-- One list from lists and single items.
local function join(...)
    local out = {}
    for _, item in ipairs({ ... }) do
        if type(item) == "table" then
            table.move(item, 1, #item, #out + 1, out)
        else
            out[#out + 1] = item
        end
    end
    return out
end

local function without(list, ...)
    local drop, out = {}, {}
    for _, item in ipairs(join(...)) do drop[item] = true end
    for _, item in ipairs(list) do
        if not drop[item] then out[#out + 1] = item end
    end
    return out
end

local function words(...) return table.concat(join(...), " ") end

if not read("src/unity.c") then die("run it from the top of the source tree") end

local system, machine = capture("uname -s -m"):match("^(%S+) (%S+)$")
local zos = system == "OS/390"
local top = capture("pwd")

-- ---- options ---------------------------------------------------------------

local std = "-std=c23"
local warn = "-Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes " ..
    "-Wconversion -Wno-sign-conversion -Wpedantic -Werror"

local opt, options = {}, {}
local function option(name, default, help, kept)
    opt[name] = default
    options[#options + 1] =
        { name = name, default = default, help = help, kept = kept }
end

-- These change what is built, so build/options lists them, and keeps the
-- ones that were set for later runs:
-- `install` after a build with a package's CFLAGS must not rebuild without.
option("CC", zos and "ibm-clang" or "clang", "the compiler", true)
-- -march is the oldest machine the build runs on, -mtune the one it is for.
local target = ""
if zos then
    -- The program needs z/OS 3.1 or later and IBM z15 (arch13) or later.
    -- -mvx is the vector facility, and -mzvector, also spelled -fzvector,
    -- its intrinsics for zvector.h.
    target = "-m64 -march=z15 -mtune=z15 -mzos-target=zosv3r1 " ..
        "-fzos-extensions -fzos-le-char-mode=ascii -mvx -mzvector " ..
        "-fzvector -fvectorize -fslp-vectorize"
elseif machine == "x86_64" then
    -- v3 has AVX2, for x64vector.h.
    target = "-m64 -march=x86-64-v3 -mtune=native"
end
option("TARGET", target, "flags for the machine, compiling and linking", true)
option("CPPFLAGS", zos and "-D_XOPEN_SOURCE=600 -D_POSIX_C_SOURCE=200809L " ..
    "-D_ALL_SOURCE -D_EXT -D_OPEN_SYS_FILE_EXT=1 -D_OPEN_SYS_EXT=1"
    or "-D_XOPEN_SOURCE=700", "feature macros", true)
option("CFLAGS", words(std, warn, "-O3"), "release build only", true)
option("LDFLAGS", "", "release build only", true)
option("LDLIBS", "", "release build only", true)

option("JOBS", "", "commands Ninja runs at once")
option("V", "", "1: show whole commands")
option("NINJA", "ninja", "samu also works")
option("PREFIX", "/usr/local", "install below this")
option("BINDIR", nil, "PREFIX/bin")
option("MANDIR", nil, "PREFIX/share/man")
option("SYSCONFDIR", nil, "PREFIX/etc")
option("DESTDIR", "", "staging directory for install")
option("FUZZTIME", "60", "fuzz: seconds for each target")
option("FUZZJOBS", "1", "fuzz: targets run at once")
option("PROOFJOBS", "4", "prove: proofs run at once")
option("ESBMC", "esbmc", "prove: the prover")
option("CLANG_FORMAT", "clang-format", "format, format-check")
option("CLANG_TIDY", "clang-tidy", "tidy")
option("CHROME", "", "docs: the browser that prints the PDFs")

local known = {}
for _, o in ipairs(options) do known[o.name] = o end

for line in (read("build/options") or ""):gmatch("[^\n]+") do
    local name, value = line:match("^([%w_]+)=(.*)$")
    if known[name] and known[name].kept then
        opt[name] = value
        known[name].remembered = true
    end
end

local goals = {}
for _, word in ipairs(arg) do
    local name, value = word:match("^([%w_]+)=(.*)$")
    if not name then
        goals[#goals + 1] = word
    elseif known[name] then
        -- build/options has a line for each.
        opt[name] = known[name].kept and value:gsub("%s+", " ") or value
        known[name].remembered = false
    else
        die("no option " .. name .. "; `lua build.lua help` lists them")
    end
end
local easy = #goals == 0
if easy then goals = { "all" } end

opt.BINDIR = opt.BINDIR or opt.PREFIX .. "/bin"
opt.MANDIR = opt.MANDIR or opt.PREFIX .. "/share/man"
opt.SYSCONFDIR = opt.SYSCONFDIR or opt.PREFIX .. "/etc"

-- ---- flags -----------------------------------------------------------------

local cc = words(opt.CC, opt.TARGET)
-- z/OS: the macros inline assembler can use.  They change r0, r1, r14 and
-- r15; the compiler warns unless that is said.  Linking takes neither flag.
local asmlib = zos and [[-mzos-asmlib="//'SYS1.MACLIB'" ]] ..
    "-mzos-asm-implicit-clobber-reg=r0,r1,r14,r15" or ""
local strict = words(opt.CPPFLAGS, std, warn)
local asan = words(strict, "-O1 -g -fsanitize=address,undefined",
    "-fno-omit-frame-pointer -fno-sanitize-recover=undefined")
local fuzzer = words(strict, "-O3 -g -fsanitize=fuzzer,address,undefined",
    "-fno-sanitize-recover=all")
local release = words(opt.CPPFLAGS, opt.CFLAGS)

-- The release build, and builds that differ from it in one flag.
local function released(flag)
    return { flags = words(release, flag), ldflags = opt.LDFLAGS,
        ldlibs = opt.LDLIBS }
end

-- A variant is one way to compile; its objects are in build/obj/VARIANT/.
-- The -check ones are for zashcheck, whose parser records more.
local variants = {
    release = released(),
    ["release-check"] = released("-DZASH_CHECK"),
    canary = released("-fstack-protector-all"),
    asan = { flags = asan },
    ["asan-check"] = { flags = asan .. " -DZASH_CHECK" },
    mvslint = { flags = asan .. " -DZASH_LINT_MVS" },
    fuzz = { flags = fuzzer .. " -DZASH_LINT_MVS" },
    fuzztool = { flags = fuzzer },
    ["fuzztool-check"] = { flags = fuzzer .. " -DZASH_CHECK" },
    tool = { flags = strict .. " -O3" },
}

-- ---- build.ninja -----------------------------------------------------------

-- Clang writes the headers a source includes to $out.d (-MMD -MF), and
-- depfile has Ninja read them there.  The other rules read no headers.
local rules = [[
rule cc
  command = $cc $asmlib $flags -Isrc -MMD -MF $out.d -c -o $out $in
  depfile = $out.d
  description = CC $out
rule link
  command = $cc $flags $ldflags -o $out $in $ldlibs
  description = LINK $out
rule lint
  command = $cc $flags -Isrc -MMD -MF $out.d -fsyntax-only $in && touch $out
  depfile = $out.d
  description = LINT $in
rule tidy
  command = $tidy -p build --quiet $in && touch $out
  description = TIDY $in
rule as
  command = as -mgoff -I CEE.SCEEMAC -aers=$listing -o $out $in
  description = AS $out
]]

local edges, defined = {}, {}

local function ninja_escape(text) return (text:gsub("%$", "$$$$")) end

-- `out` can name a second file the command writes: "FILE | OTHER".
local function edge(out, rule, inputs, vars, also)
    for file in out:gmatch("[^%s|]+") do defined[file] = true end
    local lines = { ("build %s: %s %s%s"):format(out, rule, words(inputs),
        also and " | " .. words(also) or "") }
    for name, value in pairs(vars or {}) do
        lines[#lines + 1] = ("  %s = %s"):format(name, ninja_escape(value))
    end
    table.sort(lines, function(a, b) return a > b end) -- "build" is not indented
    edges[#edges + 1] = table.concat(lines, "\n")
end

local function object(variant, source)
    local out = "build/obj/" .. variant .. "/" .. source:gsub("%.c$", ".o")
    if not defined[out] then edge(out, "cc", { source }, variants[variant]) end
    return out
end

-- A program from C sources, and from objects made some other way.
local function program(name, variant, sources, objects)
    local list = map(sources, function(s) return object(variant, s) end)
    edge(name, "link", join(list, objects or {}), variants[variant])
end

-- ---- sources ---------------------------------------------------------------

local sources = glob("src/*.c")
local tools = glob("tools/*.c")
local headers = glob("src/*.h tools/*.h")
local manuals = glob("man/*.1")

local parser = { "tools/tool_stubs.c", "src/parser.c", "src/util.c",
    "src/alias.c", "src/input.c" }
local check_sources = join("tools/zashcheck.c", parser, "src/mvsfmt.c",
    zos and "src/sys_zos.c" or {})
local fmt_sources = join("tools/zashfmt.c", parser,
    zos and { "src/mvsfmt.c", "src/sys_zos.c" } or {})

-- ---- the programs ----------------------------------------------------------

local programs = { "zash", "zashcheck", "zashfmt" }
local unity = { "src/unity.c" }

-- z/OS: the AMODE 31 stub.
local stub, stub_listing = {}, "build/obj/zos_os31.lst"
if zos then
    stub = { "build/obj/zos_os31.o" }
    edge(stub[1] .. " | " .. stub_listing, "as", { "src/zos_os31.s" }, { listing = stub_listing })
end

program("zash", "release", unity, stub)
program("zashcheck", "release-check", check_sources, stub)
program("zashfmt", "release", fmt_sources, stub)
program("zash-asan", "asan", unity)
program("zashcheck-asan", "asan-check", check_sources)
program("zashfmt-asan", "asan", fmt_sources)
program("zash-mvslint", "mvslint", { "src/unity.c", "tests/tools/mvs_sim.c" })
program("zash-spc", "canary", unity, stub)

-- ---- the test helpers ------------------------------------------------------

local helpers = "build/helpers/"
local function helper(name)
    program(helpers .. name, "tool", { "tests/tools/" .. name .. ".c" })
    return helpers .. name
end

local bench_tools = map({ "now", "cpu", "spawn" }, helper)
local suite_tools = join(helpers .. "now",
    map({ "runtest", "ptydrive", "fdstat", "simd-test" }, helper))
if zos then -- its own sleep takes whole seconds only
    program(helpers .. "csi-ascii", "tool",
        { "tests/tools/csi.c", "src/mvsfmt.c" })
    suite_tools = join(suite_tools, helper("sleep"), helpers .. "csi-ascii")
end

-- ---- zos-lint and tidy -----------------------------------------------------

-- Every source by itself with the z/OS code on; sys_zos.c and the unity
-- build against z/OS headers transcribed in tests/tools/zos-shim.
local shim = strict .. " -D_DEFAULT_SOURCE -Itests/tools/zos-shim " ..
    "-include tests/tools/zos-shim/zos_shim.h"
local shimmed = { ["src/sys_zos.c"] = true, ["src/unity.c"] = true }
local linted = map(without(sources, "src/sys_posix.c"), function(source)
    local out = "build/obj/lint/" .. source .. ".ok"
    edge(out, "lint", { source }, { flags = shimmed[source] and shim
        or strict .. " -DZASH_LINT_MVS" })
    return out
end)

-- What clang-tidy and clangd are told about each source.
local tidied = join(without(sources, "src/unity.c", "src/sys_zos.c"), tools)
local tidy_flags = {
    ["src/builtin_zos.c"] = " -DZASH_LINT_MVS",
    ["src/mvsfmt.c"] = " -DZASH_LINT_MVS",
    ["tools/zashcheck.c"] = " -DZASH_CHECK",
}
local database = "build/compile_commands.json"
local tidy_ok = map(tidied, function(source)
    local out = "build/obj/tidy/" .. source .. ".ok"
    edge(out, "tidy", { source }, nil, join(headers, ".clang-tidy", database))
    return out
end)

local function compile_commands()
    local entries = map(tidied, function(source)
        local command = words(cc, strict .. (tidy_flags[source] or ""),
            "-Isrc -c", source)
        return ('{"directory": "%s", "file": "%s", "command": "%s"}'):format(
            top, source, (command:gsub('["\\]', "\\%0")))
    end)
    return "[\n" .. table.concat(entries, ",\n") .. "\n]\n"
end

-- ---- fuzzers ---------------------------------------------------------------

-- fuzz-NAME is fuzz/NAME.c, these parts of the shell, and weak stand-ins
-- for the rest.  A harness may include the source it tests.
local core = "expand parser pattern arith var alias input mvsfmt util"
local uses = {
    arith = "arith util",
    builtins = "builtin_ext arith var alias util",
    complete = "complete var alias mvsfmt util",
    cond = "cond test " .. core,
    edit = "util",
    exec = "cond test printf builtin_ext unparse " .. core,
    expand = core,
    history = "util",
    interact = "interact edit_builtin " .. core,
    jobs = "util",
    mvsfmt = "mvsfmt util",
    opts = "util",
    parser = "parser unparse alias input util",
    pattern = "pattern util",
    printf = "printf util",
    read = "printf var alias util",
    redir = core,
    test = "test util",
    trap = "trap util",
}
local fuzzers = {}
for _, source in ipairs(without(glob("fuzz/*.c"), "fuzz/stubs.c")) do
    local name = source:match("fuzz/(.*)%.c")
    fuzzers[#fuzzers + 1] = "fuzz-" .. name
    if name == "zashcheck" or name == "zashfmt" then
        program("fuzz-" .. name,
            name == "zashcheck" and "fuzztool-check" or "fuzztool",
            join(source, parser, "src/mvsfmt.c"))
    else
        if not uses[name] then die(source .. " has no line in `uses`") end
        local parts = {}
        for part in uses[name]:gmatch("%S+") do
            parts[#parts + 1] = "src/" .. part .. ".c"
        end
        program("fuzz-" .. name, "fuzz", join(source, parts, "fuzz/stubs.c"))
    end
end

-- ---- running Ninja ---------------------------------------------------------

local configured = false
local function configure()
    if configured then return end
    configured = true
    if not try("mkdir -p build") then die("cannot write here") end
    -- A default is written as a comment: read back, it would hide a change
    -- of that default in this file.
    local kept = { "# The options of this build.  Those set, here or on the " ..
        "command line, stay\n# until `lua build.lua clean`; a # marks a default.\n" }
    for _, o in ipairs(options) do
        if o.kept then
            local set = opt[o.name] ~= o.default
            kept[#kept + 1] = ("%s%s=%s\n"):format(set and "" or "# ", o.name,
                opt[o.name])
            if set and o.remembered then
                print(("%s=%s (from build/options)"):format(o.name, opt[o.name]))
            end
        end
    end
    write("build/options", table.concat(kept))
    write(database, compile_commands())
    write("build/build.ninja", table.concat({
        "# Written by build.lua.",
        "builddir = build",
        "cc = " .. ninja_escape(cc),
        "asmlib = " .. asmlib,
        "tidy = " .. ninja_escape(opt.CLANG_TIDY),
        rules .. table.concat(edges, "\n"),
        "",
    }, "\n"))
end

local function make(files)
    if #files == 0 then return end
    if not have(opt.NINJA) then
        die("needs Ninja (ninja-build.org); NINJA=PATH names another one")
    elseif not have(opt.CC:match("%S+") or "''") then
        die("no compiler " .. opt.CC .. "; CC=NAME names another one")
    end
    configure()
    if not try(words(opt.NINJA, "-f build/build.ninja",
        opt.V ~= "" and "-v" or {}, opt.JOBS ~= "" and "-j " .. opt.JOBS or {},
        files)) then
        os.exit(1)
    end
end

-- ---- tasks -----------------------------------------------------------------

local tasks, task_order = {}, {}
local function task(name, help, needs, fn)
    tasks[name] = { help = help, needs = needs, fn = fn or function() end }
    task_order[#task_order + 1] = name
end

local function zos_task(name, help, needs, fn)
    task(name, "z/OS: " .. help, zos and needs or {}, zos and fn or
        function() die(name .. " needs z/OS") end)
end

-- The command for the test suite, with these variables in its environment.
local function suite_command(shell, environment)
    return words(environment or {}, ('PATH=%s:"$PATH"'):format(
        q(top .. "/build/helpers")), "./build/helpers/runtest", shell)
end

local function suite(shell, environment)
    run(suite_command(shell, environment))
end

task("all", "zash, zashcheck and zashfmt; the default", programs)

task("check", "the test suite", join(programs, suite_tools), function()
    suite("./zash")
end)

task("conform", "FreeBSD's sh regression suite", { "zash" }, function()
    run("sh tests/conformance/fetch-freebsd.sh")
    run("sh tests/conformance/freebsd.sh ./zash")
end)

task("bench", "compare with other shells", join("zash", bench_tools), function()
    run("./zash bench/run.sh " .. q(top .. "/zash"))
    run("./zash bench/startup.sh " .. q(top .. "/zash"))
end)

task("asan", "the suite under ASan, UBSan and LSan",
    join("zash-asan", "zashcheck-asan", "zashfmt-asan", suite_tools), function()
        suite("./zash-asan", {
            "ASAN_OPTIONS=detect_leaks=1:abort_on_error=0",
            "ZASH_TEST_SKIP=perf/startup",
            "ZASHCHECK=" .. q(top .. "/zashcheck-asan"),
            "ZASHFMT=" .. q(top .. "/zashfmt-asan"),
        })
    end)

task("mvs-paths-linux-asan", "the same, z/OS code over a simulated MVS",
    join("zash-mvslint", suite_tools), function()
        suite("./zash-mvslint", "ASAN_OPTIONS=detect_leaks=1 " ..
            "ZASH_TEST_SKIP=perf/startup")
    end)

-- Skipped: what needs posix_spawn() errors or a lower descriptor limit.
task("valgrind", "the suite under Valgrind", join("zash", suite_tools), function()
    suite("./zash", {
        "ZASH_TEST_WRAP='valgrind -q --error-exitcode=99 --trace-children=no " ..
        "--leak-check=full --errors-for-leak-kinds=definite'",
        "ZASH_TEST_SKIP='posix/execfail posix/cmdsub-stderr " ..
        "posix/shell-startup-input scripts/library zash/ulimit zash/diag-bound " ..
        "zash/subshell-script-fd proc/notfound perf/startup'",
    })
end)

task("coverage", "line coverage, into cov/ (llvm-cov)", {}, function()
    run("rm -rf cov && mkdir cov")
    run(words(cc, strict, "-O0 --coverage -DZASH_COVERAGE -o cov/zash",
        "src/unity.c"))
    if not try("sh tests/run.sh cov/zash") then print("some tests failed") end
    run("llvm-cov gcov -o cov cov/zash-*.gcda >cov/gcov.log 2>&1 && mv *.gcov cov/")
    for file, percent, lines in read("cov/gcov.log"):gmatch(
        "File '(src/[^']*)'\nLines executed:(%S+) of (%d+)") do
        print(("%-24s %7s of %s"):format(file, percent, lines))
    end
end)

task("zos-lint", "compile the z/OS code on Linux, check linkage", linted, function()
    local text = read("src/unity.c")
    for _, source in ipairs(without(sources, "src/unity.c")) do
        local name = source:match("[^/]*$")
        if not text:find('#include "' .. name .. '"', 1, true) then
            die("src/unity.c does not include " .. name)
        end
    end
    run("CC=" .. q(cc) .. " sh ci/check-linkage.sh")
end)

task("fuzz", "run each fuzzer FUZZTIME seconds", fuzzers, function()
    run(("printf '%%s\\n' %s | xargs -P %s -I '{}' sh fuzz/run.sh '{}' %s")
        :format(words(fuzzers), opt.FUZZJOBS, opt.FUZZTIME))
end)

task("prove", "the ESBMC proofs", {}, function()
    run(("ESBMC=%s sh formal/run.sh -j %s"):format(q(opt.ESBMC), opt.PROOFJOBS))
end)

local formatted = words(glob("src/*.[ch] tools/*.[ch]"))
task("format", "clang-format the sources", {}, function()
    run(words(opt.CLANG_FORMAT, "-i", formatted))
end)
task("format-check", "check their format", {}, function()
    run(words(opt.CLANG_FORMAT, "--dry-run --Werror", formatted))
end)
task("tidy", "clang-tidy the sources that changed", tidy_ok)
task("compdb", database .. ", for clangd", {}, configure)

-- ---- z/OS: the machine code ------------------------------------------------

zos_task("zos-dasm", "ASMDASM disassembly of ./zash, build/dasm/", { "zash" },
    function() run("./zash tools/dasm.sh ./zash build/dasm") end)

zos_task("zos-dasmcheck", "check build/dasm/zash.s for SIMD regressions",
    { "zash" }, function()
        run("./zash tools/dasm.sh ./zash build/dasm")
        run("./zash tools/dasm-check.sh build/dasm/zash.s")
    end)

-- STANDARDS.md 6.4: the stub ends the 31-bit save chain and sets
-- CEELCA_SAVSTACK before the call, and clears it after.
zos_task("zos-thunkcheck", "prove the stub's save chain from its listing",
    { "zash" }, function()
        local steps = {
            back = " ST    R0,4(,R13)",
            forward = " ST    R0,8(,R13)",
            save = " STG   R4,SAVSTACK",
            call = " BASR  R14,R15",
            reload = " LG    R4,SAVSTACK",
            clear = " MVGHI SAVSTACK",
        }
        local at, number = {}, 0
        for line in io.lines(stub_listing) do
            number = number + 1
            for step, text in pairs(steps) do
                if line:find(text, 1, true) then
                    at[step] = number
                    print(line)
                end
            end
        end
        for _, pair in ipairs({ { "back", "call" }, { "forward", "call" },
            { "save", "call" }, { "call", "reload" }, { "reload", "clear" } }) do
            local first, second = at[pair[1]], at[pair[2]]
            if not (first and second and first < second) then
                die(("FAIL: no %s before %s"):format(pair[1], pair[2]))
            end
        end
        print("PASS save chain terminated, SAVSTACK set around the call")
    end)

-- ---- z/OS: the suite under Language Environment's checkers -----------------

-- IBM says not to combine the two heap checkers.  HEAPCHK does not see into
-- pool cells, so pools are off; the STORAGE fills make stale reads show.
local heapchk = "HEAPCHK(ON) HEAPPOOLS(OFF) HEAPPOOLS64(OFF) STORAGE(FE,DE,NONE)"
local heapzones = "HEAPZONES(32,ABEND,32,ABEND)"

-- HEAPCHK walks the whole heap at every request, which takes these two, with
-- their large values, many minutes.  HEAPZONES runs them.
local huge = "scripts/bigdata zos/tag-chars"

-- One run of the suite for each { run-time options, tests to skip }.  A
-- failure does not stop the next run, which looks for something else.
local function checked(shell, ...)
    run("rm -rf build/dump && mkdir -p build/dump")
    local ok = true
    for _, pass in ipairs({ ... }) do
        ok = attempt(suite_command(shell, {
            "_CEE_RUNOPTS='TRAP(ON),TERMTHDACT(UADUMP)," .. pass[1] .. "'",
            "_CEE_DMPTARG=" .. q(top .. "/build/dump"),
            "ZASH_TEST_SKIP=" .. q(pass[2] or ""),
        })) and ok
    end
    -- A test asks for leak reports, which are dumps at a normal end.
    for _, dump in ipairs(glob("build/dump/* 2>/dev/null")) do
        if not read(dump):find("Normal termination occurred", 1, true) then
            print("dump of a crash: " .. dump)
        end
    end
    if not ok then die("the suite failed") end
end

zos_task("zos-heapcheck", "the suite under HEAPCHK, then HEAPZONES",
    tasks.check.needs, function()
        checked("./zash", { heapchk, huge }, { heapzones })
    end)

zos_task("zos-stackcheck", "the suite with stack canaries and HEAPCHK",
    join("zash-spc", suite_tools), function()
        checked("./zash-spc", { heapchk, huge })
    end)

-- zash/limits runs out of storage here: every live allocation costs an entry.
zos_task("zos-leakcheck", "the suite, leak reports in build/leaks",
    tasks.check.needs, function()
        run("rm -rf build/leaks && mkdir -p build/leaks")
        suite("./zash", { "_CEE_RUNOPTS='HEAPCHK(ON,0,0,16,0)'",
            "_CEE_DMPTARG=" .. q(top .. "/build/leaks"),
            "ZASH_TEST_SKIP=zash/limits" })
        print("reports in build/leaks: " .. capture("ls build/leaks | wc -l"))
    end)

zos_task("zos-storage", "heap and stack use", { "zash" }, function()
    run("sh bench/storage.sh ./zash build/storage")
end)

-- ---- documentation, into build/docs/ ---------------------------------------

-- The PDF needs pdflatex and, on Fedora, texlive-{amsfonts,wasysym,fancyhdr,
-- cmap,tocbibind,etoolbox,float,varwidth,adjustbox,alphalph,caption,
-- changepage,enumitem,etoc,fancyvrb,geometry,hanging,multirow,natbib,
-- newunicodechar,stackengine,tabularray,tocloft,ulem,xltabular,ec,cm-super,
-- metafont,collection-fontsrecommended}.
local function reference()
    run("mkdir -p build/docs && rm -rf build/docs/html build/docs/latex")
    run("doxygen Doxyfile")
    if not have("pdflatex") then
        return print("no pdflatex: build/docs/html only")
    end
    run("make -C build/docs/latex >build/docs/latex.log 2>&1")
    run("cp build/docs/latex/refman.pdf build/docs/zash-reference.pdf")
end

local function page(name, browser)
    local base = "build/docs/" .. name
    -- The logo in place of the README's block of badges.
    write(base .. ".md", (read(name .. ".md"):gsub(
        '<p align="center">\n.-\n</p>\n', '<p align="center"><img ' ..
        'src="docs/zash-logo.svg" alt="zash" width="128"></p>\n', 1)))
    run(("pandoc -s -f markdown --embed-resources --resource-path=. " ..
        "--metadata pagetitle='zash %s' --css docs/style.css -o %s.html %s.md")
        :format(name, base, base))
    if browser == "" then return print("no browser: " .. base .. ".html only") end
    run(q(browser) .. " --headless --disable-gpu --no-sandbox " ..
        "--no-pdf-header-footer --user-data-dir=build/docs/.chrome " ..
        "--print-to-pdf=" .. q(top .. "/" .. base .. ".pdf") .. " " ..
        q("file://" .. top .. "/" .. base .. ".html") .. " >/dev/null 2>&1")
end

task("doc", "the source reference (Doxygen)", {}, reference)
task("docs", "that, README and DESIGN (pandoc, and Chrome for PDF)", {}, function()
    reference()
    local browser = opt.CHROME ~= "" and opt.CHROME or capture(
        "command -v google-chrome || command -v chromium || " ..
        "command -v chromium-browser")
    page("README", browser)
    page("DESIGN", browser)
end)
task("man", "check that the manual pages render", {}, function()
    run("groff -mdoc -Tutf8 -ww -z " .. words(manuals))
end)

-- ---- install and package ---------------------------------------------------

task("install", "install below DESTDIR and PREFIX", programs, function()
    local bin = q(opt.DESTDIR .. opt.BINDIR)
    local man = opt.DESTDIR .. opt.MANDIR
    local etc = q(opt.DESTDIR .. opt.SYSCONFDIR)
    run(words("mkdir -p", bin, q(man .. "/man1"), etc, q(opt.DESTDIR .. opt.SYSCONFDIR .. "/skel")))
    run(words("cp", programs, bin))
    run(words("cp", manuals, q(man .. "/man1")))
    run(("[ -f %s/zashrc ] || cp packaging/zashrc %s/zashrc"):format(etc, etc))
    run(("[ -f %s/skel/.zashrc ] || cp packaging/skel.zashrc %s/skel/.zashrc"):format(etc, etc))
    run(("[ -f %s/skel/.profile ] || cp packaging/skel.profile %s/skel/.profile"):format(etc, etc))
    if not zos then return end

    -- Tag the text, and format the manual for the system's man.  groff writes
    -- ASCII to a file that is tagged so, and EBCDIC to an untagged one.
    run(("chtag -tc ISO8859-1 %s/zashrc %s/skel/.zashrc %s/skel/.profile"):format(etc, etc, etc))
    run("mkdir -p " .. q(man .. "/cat1"))
    for _, source in ipairs(manuals) do
        local name = source:match("[^/]*$")
        run("chtag -tc ISO8859-1 " .. q(man .. "/man1/" .. name))
        local cat = q(man .. "/cat1/" .. name)
        run((": >%s && chtag -tc ISO8859-1 %s"):format(cat, cat))
        if not try(("groff -mdoc -Tascii -P-cbo %s 2>/dev/null >%s && [ -s %s ]")
            :format(source, cat, cat)) then
            run("rm -f " .. cat)
            print("groff cannot format " .. source .. ": not in cat1/")
        end
    end
end)

task("dist", "source tarball of HEAD, in build/", {}, function()
    local version = read("src/shell.h"):match('#define ZASH_VERSION "([^"]*)"')
    run(("mkdir -p build && git archive --format=tar.gz --prefix=zash-%s/ " ..
        "-o build/zash-%s.tar.gz HEAD"):format(version, version))
end)
task("rpm", "RPM packages of HEAD, in build/rpm/", {}, function()
    run("sh packaging/rpm/build.sh")
end)
task("deb", "Debian packages of HEAD, in build/deb/", {}, function()
    run("sh packaging/deb/build.sh")
end)

-- By pattern, so that a new target needs no line here (STANDARDS.md 7.2).
task("clean", "remove everything the build and the tests write", {}, function()
    run("rm -rf build cov tests/out fuzz/corpus")
    run("rm -f *.o src/*.o *.txt zash* fuzz-*")
end)

task("help", "this list", {}, function()
    print("usage: ./build.lua [NAME=value ...] [TARGET ...]\n\ntargets:")
    for _, name in ipairs(task_order) do
        print(("  %-21s %s"):format(name, tasks[name].help))
    end
    print("  FILE                  any file Ninja makes: zash-asan, fuzz-arith\n" ..
        "\noptions (*: kept for later runs until `clean`):")
    for _, o in ipairs(options) do
        print(("  %-13s%s %s%s"):format(o.name, o.kept and "*" or " ", o.help,
            (o.default or "") ~= "" and " [" .. o.default .. "]" or ""))
    end
end)

-- ---- main ------------------------------------------------------------------

for _, goal in ipairs(goals) do
    if not tasks[goal] and not defined[goal] then
        die("no target " .. goal .. "; `./build.lua help` lists them")
    end
end

local files = {}
for _, goal in ipairs(goals) do
    local t = tasks[goal]
    if t then
        make(join(files, t.needs))
        files = {}
        t.fn()
    else
        files[#files + 1] = goal
    end
end
make(files)

if easy then
    print("Built " .. table.concat(programs, ", ") .. ".  Next: ./build.lua " ..
        "check, ./build.lua install, or ./build.lua help.")
end
