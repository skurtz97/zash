#!/bin/sh
# The build of zash: ./build.sh [-h | --help] [-u | --usage] [NAME=value ...] [TARGET ...]
#
# `build.sh` alone builds everything a user runs; `./build.sh --help` lists
# the targets and options.  Requires a POSIX shell (runs under dash, zash, and
# IBM's /bin/sh ksh88 on z/OS).  Uses Ninja or samu when found on PATH or in
# standard system directories, and falls back to generating a .POSIX:
# build/Makefile for POSIX make (including IBM /bin/make) otherwise.
# A target is a file or a task:
#
#   file  Ninja (build/build.ninja) or POSIX make (build/Makefile) makes it
#         and rebuilds only what changed.
#   task  a shell function, run when the files it needs are up to date.
#
# Kept strictly POSIX / IBM ksh88 compatible: no `local`, no arrays, no [[ ]],
# no `export VAR=val`.
set -eu

die() {
    printf 'build.sh: %s\n' "$1" >&2
    exit 1
}

have() {
    command -v "$1" >/dev/null 2>&1
}

attempt() {
    printf '%s\n' "$1"
    sh -c "$1"
}

run() {
    if ! attempt "$1"; then
        die "that command failed"
    fi
}

# Single-quote one argument for the shell.
q() {
    case $1 in
    *"'"*) printf "'%s'" "$(printf '%s' "$1" | sed "s/'/'\\\\''/g")" ;;
    *) printf "'%s'" "$1" ;;
    esac
}

# Escape '$' for Ninja.
ninja_escape() {
    case $1 in
    *'$'*) printf '%s' "$1" | sed 's/\$/\$\$/g' ;;
    *) printf '%s' "$1" ;;
    esac
}

# Collapse runs of whitespace to single spaces (for build/options).
collapse_ws() {
    printf '%s\n' "$1" | awk '{
        $1 = $1
        print
    }'
}

# Write stdin to $1 only if contents differ (preserves mtime).
write_if_changed() {
    _wic_path=$1
    _wic_tmp="build/.tmp.$$"
    rm -f "$_wic_tmp"
    if [ "$zos" = 1 ]; then
        : >"$_wic_tmp"
        chtag -tc ISO8859-1 "$_wic_tmp"
    fi
    cat >"$_wic_tmp"
    if [ -f "$_wic_path" ] && cmp -s "$_wic_path" "$_wic_tmp"; then
        rm -f "$_wic_tmp"
    else
        mv -f "$_wic_tmp" "$_wic_path"
    fi
}

if [ ! -f src/unity.c ]; then
    die "run it from the top of the source tree"
fi

system=$(uname -s)
machine=$(uname -m)
zos=0
if [ "$system" = "OS/390" ]; then
    zos=1
fi
top=$(pwd)

# ---- options ---------------------------------------------------------------

std='-std=c23'
warn='-Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wconversion -Wno-sign-conversion -Wpedantic -Werror'

if [ "$zos" = 1 ]; then
    def_CC='ibm-clang'
    # The program needs z/OS 3.1 or later and IBM z15 (arch13) or later.
    def_TARGET='-m64 -march=z15 -mtune=z15 -mzos-target=zosv3r1 -fzos-extensions -fzos-le-char-mode=ascii -mvx -mzvector -fzvector -fvectorize -fslp-vectorize'
    def_CPPFLAGS='-D_XOPEN_SOURCE=600 -D_POSIX_C_SOURCE=200809L -D_ALL_SOURCE -D_EXT -D_OPEN_SYS_FILE_EXT=1 -D_OPEN_SYS_EXT=1'
else
    def_CC='clang'
    if [ "$machine" = 'x86_64' ]; then
        # v3 has AVX2, for x64vector.h.
        def_TARGET='-m64 -march=x86-64-v3 -mtune=native'
    else
        def_TARGET=''
    fi
    def_CPPFLAGS='-D_XOPEN_SOURCE=700'
fi
def_CFLAGS="$std $warn -O3"
def_LDFLAGS=''
if [ "$system" = 'Linux' ]; then
    def_LDLIBS='-ldl'
else
    def_LDLIBS=''
fi

OPT_CC=$def_CC
OPT_TARGET=$def_TARGET
OPT_CPPFLAGS=$def_CPPFLAGS
OPT_CFLAGS=$def_CFLAGS
OPT_LDFLAGS=$def_LDFLAGS
OPT_LDLIBS=$def_LDLIBS

REM_CC=0
REM_TARGET=0
REM_CPPFLAGS=0
REM_CFLAGS=0
REM_LDFLAGS=0
REM_LDLIBS=0

OPT_JOBS=''
OPT_V=''
OPT_NINJA=''
OPT_MAKE='make'
OPT_PREFIX='/usr/local'
OPT_LIBZSYS=''
OPT_BINDIR=''
OPT_LIBDIR=''
OPT_INCLUDEDIR=''
OPT_MANDIR=''
OPT_SYSCONFDIR=''
OPT_DESTDIR=''
OPT_FUZZTIME='60'
OPT_FUZZJOBS='1'
OPT_PROOFJOBS='4'
OPT_ESBMC='esbmc'
OPT_CLANG_FORMAT='clang-format'
OPT_CLANG_TIDY='clang-tidy'
OPT_CHROME=''

print_usage() {
    cat <<'EOF'
usage: ./build.sh [-h | --help] [-u | --usage] [NAME=value ...] [TARGET ...]
Run './build.sh --help' for the full list of targets and options.
EOF
}

print_help() {
    cat <<EOF
usage: ./build.sh [-h | --help] [-u | --usage] [NAME=value ...] [TARGET ...]

flags:
  -h, --help            show this help and exit
  -u, --usage           show brief usage and exit

targets:
  all                   zash, zashcheck and zashfmt; the default
  check                 the test suite
  conform               FreeBSD's sh regression suite
  bench                 compare with other shells
  asan                  the suite under ASan, UBSan and LSan
  mvs-paths-linux-asan  the same, z/OS code over a simulated MVS
  valgrind              the suite under Valgrind
  coverage              line coverage, into cov/ (llvm-cov)
  zos-lint              compile the z/OS code on Linux, check linkage
  fuzz                  run each fuzzer FUZZTIME seconds
  prove                 the ESBMC proofs
  format                clang-format the sources
  format-check          check their format
  tidy                  clang-tidy the sources that changed
  compdb                build/compile_commands.json, for clangd
  zos-dasm              z/OS: ASMDASM disassembly of ./zash, build/dasm/
  zos-dasmcheck         z/OS: check build/dasm/zash.s for SIMD regressions
  zos-thunkcheck        z/OS: prove the stub's save chain from its listing
  zos-heapcheck         z/OS: the suite under HEAPCHK, then HEAPZONES
  zos-stackcheck        z/OS: the suite with stack canaries and HEAPCHK
  zos-leakcheck         z/OS: the suite, leak reports in build/leaks
  zos-storage           z/OS: heap and stack use
  doc                   the source reference (Doxygen)
  docs                  that, README and DESIGN (pandoc, and Chrome for PDF)
  man                   check that the manual pages render
  install               install below DESTDIR and PREFIX
  dist                  source tarball of HEAD, in build/
  rpm                   RPM packages of HEAD, in build/rpm/
  deb                   Debian packages of HEAD, in build/deb/
  clean                 remove everything the build and the tests write
  usage                 brief usage line
  help                  this list
  FILE                  any file the build makes: zash-asan, fuzz-arith

options (*: kept for later runs until \`clean\`):
  CC           * the compiler [$def_CC]
  TARGET       * flags for the machine, compiling and linking${def_TARGET:+ [$def_TARGET]}
  CPPFLAGS     * feature macros [$def_CPPFLAGS]
  CFLAGS       * release build only [$def_CFLAGS]
  LDFLAGS      * release build only
  LDLIBS       * release build only
  JOBS           commands Ninja runs at once
  V              1: show whole commands
  NINJA          ninja or samu path, or 'none' to force make [auto]
  MAKE           POSIX make used when Ninja/samu is absent [make]
  PREFIX         install below this [/usr/local]
  BINDIR         PREFIX/bin
  MANDIR         PREFIX/share/man
  SYSCONFDIR     PREFIX/etc
  DESTDIR        staging directory for install
  FUZZTIME       fuzz: seconds for each target [60]
  FUZZJOBS       fuzz: targets run at once [1]
  PROOFJOBS      prove: proofs run at once [4]
  ESBMC          prove: the prover [esbmc]
  CLANG_FORMAT   format, format-check [clang-format]
  CLANG_TIDY     tidy [clang-tidy]
  CHROME         docs: the browser that prints the PDFs
  LIBZSYS        optional libzsys install prefix (or 'none' to disable)
EOF
}

# Restore kept options from build/options.
if [ -f build/options ]; then
    while IFS= read -r _line || [ -n "$_line" ]; do
        case $_line in
        '' | '#'*) continue ;;
        *=*)
            _k=${_line%%=*}
            _v=${_line#*=}
            case $_k in
            CC) OPT_CC=$_v; REM_CC=1 ;;
            TARGET) OPT_TARGET=$_v; REM_TARGET=1 ;;
            CPPFLAGS) OPT_CPPFLAGS=$_v; REM_CPPFLAGS=1 ;;
            CFLAGS) OPT_CFLAGS=$_v; REM_CFLAGS=1 ;;
            LDFLAGS) OPT_LDFLAGS=$_v; REM_LDFLAGS=1 ;;
            LDLIBS) OPT_LDLIBS=$_v; REM_LDLIBS=1 ;;
            esac
            ;;
        esac
    done <build/options
fi

goals=''
easy=1
while [ "$#" -gt 0 ]; do
    _arg=$1
    shift
    case $_arg in
    -h | --help | -\?)
        print_help
        exit 0
        ;;
    -u | --usage)
        print_usage
        exit 0
        ;;
    -*)
        die "unknown option $_arg; './build.sh --help' lists them"
        ;;
    *=*)
        _k=${_arg%%=*}
        _v=${_arg#*=}
        case $_k in
        CC) OPT_CC=$(collapse_ws "$_v"); REM_CC=0 ;;
        TARGET) OPT_TARGET=$(collapse_ws "$_v"); REM_TARGET=0 ;;
        CPPFLAGS) OPT_CPPFLAGS=$(collapse_ws "$_v"); REM_CPPFLAGS=0 ;;
        CFLAGS) OPT_CFLAGS=$(collapse_ws "$_v"); REM_CFLAGS=0 ;;
        LDFLAGS) OPT_LDFLAGS=$(collapse_ws "$_v"); REM_LDFLAGS=0 ;;
        LDLIBS) OPT_LDLIBS=$(collapse_ws "$_v"); REM_LDLIBS=0 ;;
        JOBS) OPT_JOBS=$_v ;;
        V) OPT_V=$_v ;;
        NINJA) OPT_NINJA=$_v ;;
        MAKE) OPT_MAKE=$_v ;;
        PREFIX) OPT_PREFIX=$_v ;;
        LIBZSYS) OPT_LIBZSYS=$_v ;;
        BINDIR) OPT_BINDIR=$_v ;;
        LIBDIR) OPT_LIBDIR=$_v ;;
        INCLUDEDIR) OPT_INCLUDEDIR=$_v ;;
        MANDIR) OPT_MANDIR=$_v ;;
        SYSCONFDIR) OPT_SYSCONFDIR=$_v ;;
        DESTDIR) OPT_DESTDIR=$_v ;;
        FUZZTIME) OPT_FUZZTIME=$_v ;;
        FUZZJOBS) OPT_FUZZJOBS=$_v ;;
        PROOFJOBS) OPT_PROOFJOBS=$_v ;;
        ESBMC) OPT_ESBMC=$_v ;;
        CLANG_FORMAT) OPT_CLANG_FORMAT=$_v ;;
        CLANG_TIDY) OPT_CLANG_TIDY=$_v ;;
        CHROME) OPT_CHROME=$_v ;;
        *) die "no option $_k; './build.sh --help' lists them" ;;
        esac
        ;;
    *)
        easy=0
        goals="${goals:+$goals }$_arg"
        ;;
    esac
done
if [ "$easy" = 1 ]; then
    goals='all'
fi

if [ -z "$OPT_BINDIR" ]; then OPT_BINDIR="$OPT_PREFIX/bin"; fi
if [ -z "$OPT_LIBDIR" ]; then OPT_LIBDIR="$OPT_PREFIX/lib"; fi
if [ -z "$OPT_INCLUDEDIR" ]; then OPT_INCLUDEDIR="$OPT_PREFIX/include"; fi

libzsys_inc=''
libzsys_lib=''
if [ "$OPT_LIBZSYS" != 'none' ] && [ "$OPT_LIBZSYS" != '0' ]; then
    _lz_candidates=''
    if [ -n "$OPT_LIBZSYS" ]; then
        _lz_candidates=$OPT_LIBZSYS
    else
        if command -v pkg-config >/dev/null 2>&1 &&
            pkg-config --exists libzsys 2>/dev/null; then
            _lz_pc=$(pkg-config --variable=prefix libzsys 2>/dev/null || true)
            [ -n "$_lz_pc" ] && _lz_candidates="$_lz_pc"
        fi
        _lz_candidates="${_lz_candidates:+$_lz_candidates }$HOME/.local $OPT_PREFIX"
    fi
    for _lzp in $_lz_candidates; do
        if [ -f "$_lzp/include/zsys/zsys.h" ]; then
            if [ "$zos" = 1 ] && [ -f "$_lzp/lib/libzsys.x" ]; then
                libzsys_inc="$_lzp/include"
                libzsys_lib="$_lzp/lib"
                break
            elif [ "$zos" = 0 ] && [ -f "$_lzp/lib/libzsys.so" ]; then
                libzsys_inc="$_lzp/include"
                libzsys_lib="$_lzp/lib"
                break
            fi
        fi
    done
    if [ -n "$OPT_LIBZSYS" ] && [ -z "$libzsys_inc" ]; then
        die "LIBZSYS=$OPT_LIBZSYS does not contain include/zsys/zsys.h and lib/libzsys"
    fi
fi
if [ -z "$OPT_MANDIR" ]; then OPT_MANDIR="$OPT_PREFIX/share/man"; fi
if [ -z "$OPT_SYSCONFDIR" ]; then OPT_SYSCONFDIR="$OPT_PREFIX/etc"; fi

# Resolve build backend: Ninja/samu on PATH or standard system dirs, else .POSIX: make.
build_tool='make'
ninja_bin=''
case $OPT_NINJA in
none | make)
    build_tool='make'
    ;;
'')
    if _nb=$(command -v ninja 2>/dev/null); then
        build_tool='ninja'
        ninja_bin=$_nb
    elif _nb=$(command -v samu 2>/dev/null); then
        build_tool='ninja'
        ninja_bin=$_nb
    else
        for _d in /usr/bin /usr/local/bin /usr/local/zopen/usr/local/bin \
            /opt/local/bin /opt/homebrew/bin "${HOME:-}/.local/bin" \
            "${HOME:-}/zopen/usr/local/bin"; do
            if [ -x "$_d/ninja" ] && [ ! -d "$_d/ninja" ]; then
                build_tool='ninja'
                ninja_bin="$_d/ninja"
                break
            fi
            if [ -x "$_d/samu" ] && [ ! -d "$_d/samu" ]; then
                build_tool='ninja'
                ninja_bin="$_d/samu"
                break
            fi
        done
    fi
    ;;
*)
    build_tool='ninja'
    ninja_bin=$OPT_NINJA
    ;;
esac

TAB=$(printf '\t')
if [ -n "$OPT_V" ]; then
    make_q=''
else
    make_q='@'
fi

# ---- flags -----------------------------------------------------------------

cc="$OPT_CC${OPT_TARGET:+ $OPT_TARGET}"
if [ "$zos" = 1 ]; then
    asmlib="-mzos-asmlib=\"//'SYS1.MACLIB'\" -mzos-asm-implicit-clobber-reg=r0,r1,r14,r15"
else
    asmlib=''
fi
strict="$OPT_CPPFLAGS $std $warn"
asan="$strict -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined"
fuzzer="$strict -O3 -g -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all"
release="$OPT_CPPFLAGS $OPT_CFLAGS"

variant_flags() {
    case $1 in
    release) printf '%s' "$release" ;;
    release-check) printf '%s' "$release -DZASH_CHECK" ;;
    canary) printf '%s' "$release -fstack-protector-all" ;;
    asan) printf '%s' "$asan" ;;
    asan-check) printf '%s' "$asan -DZASH_CHECK" ;;
    mvslint) printf '%s' "$asan -DZASH_LINT_MVS" ;;
    fuzz) printf '%s' "$fuzzer -DZASH_LINT_MVS -DZASH_FUZZ_LAST_ARG" ;;
    fuzztool) printf '%s' "$fuzzer" ;;
    fuzztool-check) printf '%s' "$fuzzer -DZASH_CHECK" ;;
    tool) printf '%s' "$strict -O3" ;;
    preload) printf '%s' "$strict -O3 -fPIC" ;;
    plugin)
        if [ "$zos" = 1 ]; then
            printf '%s' "$release"
        else
            printf '%s' "$strict -O3 -fPIC"
        fi
        ;;
    plugin-zsys)
        if [ "$zos" = 1 ]; then
            printf '%s' "$release -I$libzsys_inc"
        else
            printf '%s' "$strict -O3 -fPIC -I$libzsys_inc"
        fi
        ;;
    *) die "unknown variant $1" ;;
    esac
}

variant_ldflags() {
    case $1 in
    release | release-check | canary) printf '%s' "$OPT_LDFLAGS" ;;
    preload | plugin | plugin-zsys) printf '%s' '-shared' ;;
    *) ;;
    esac
}

variant_ldlibs() {
    case $1 in
    release | release-check | canary) printf '%s' "$OPT_LDLIBS" ;;
    asan | asan-check | mvslint)
        if [ "$system" = 'Linux' ]; then printf '%s' '-ldl'; fi
        ;;
    plugin-zsys)
        if [ "$zos" = 1 ]; then
            printf '%s' "$libzsys_lib/libzsys.x"
        else
            printf '%s' "-L$libzsys_lib -lzsys -Wl,-rpath,$libzsys_lib"
        fi
        ;;
    *) ;;
    esac
}

# ---- sources ---------------------------------------------------------------

sources=$(LC_ALL=C ls src/*.c)
plugins_src=$(LC_ALL=C ls plugins/*.c 2>/dev/null || true)
tools=$(LC_ALL=C ls tools/*.c)
headers=$(LC_ALL=C ls src/*.h tools/*.h include/*.h)
manuals=$(LC_ALL=C ls man/*.1)

sources_ws=$(printf '%s\n' "$sources" | tr '\n' ' ')
plugins_ws=$(printf '%s\n' "$plugins_src" | tr '\n' ' ')
tools_ws=$(printf '%s\n' "$tools" | tr '\n' ' ')
headers_ws=$(printf '%s\n' "$headers" | tr '\n' ' ')
manuals_ws=$(printf '%s\n' "$manuals" | tr '\n' ' ')

parser_srcs='tools/tool_stubs.c src/parser.c src/util.c src/alias.c src/input.c'
if [ "$zos" = 1 ]; then
    check_srcs="tools/zashcheck.c $parser_srcs src/mvsfmt.c src/sys_zos.c"
    fmt_srcs="tools/zashfmt.c $parser_srcs src/mvsfmt.c src/sys_zos.c"
else
    check_srcs="tools/zashcheck.c $parser_srcs src/mvsfmt.c"
    fmt_srcs="tools/zashfmt.c $parser_srcs"
fi

programs='zash zashcheck zashfmt'
asm_srcs=''
stubs=''
stub_listings=''
if [ "$zos" = 1 ]; then
    # Keep zos_os31.s first so ZASHOS31 stays ESDID 0001 for tools/dasm.sh.
    if [ -f src/zos_os31.s ]; then
        asm_srcs='src/zos_os31.s'
    fi
    for _s in src/*.s; do
        [ -f "$_s" ] || continue
        [ "$_s" = 'src/zos_os31.s' ] && continue
        asm_srcs="${asm_srcs:+$asm_srcs }$_s"
    done
    for _s in $asm_srcs; do
        _sb=${_s##*/}
        _sb=${_sb%.s}
        stubs="${stubs:+$stubs }build/obj/$_sb.o"
        stub_listings="${stub_listings:+$stub_listings }build/obj/$_sb.lst"
    done
fi

# ---- build graph builder (Ninja or .POSIX: Makefile) -----------------------

DEFINED=' '
NINJA_EDGES=''
MAKE_RULES=''

add_defined() {
    for _tok in $1; do
        case $_tok in
        '|') continue ;;
        *)
            case $DEFINED in
            *" $_tok "*) ;;
            *) DEFINED="$DEFINED$_tok " ;;
            esac
            ;;
        esac
    done
}

is_defined() {
    case $DEFINED in
    *" $1 "*) return 0 ;;
    *) return 1 ;;
    esac
}

emit_obj() {
    _eo_var=$1
    _eo_src=$2
    _eo_obj="build/obj/$_eo_var/${_eo_src%.c}.o"
    if ! is_defined "$_eo_obj"; then
        add_defined "$_eo_obj"
        _eo_fl=$(ninja_escape "$(variant_flags "$_eo_var")")
        if [ "$build_tool" = 'ninja' ]; then
            NINJA_EDGES="${NINJA_EDGES}build $_eo_obj: cc $_eo_src
  flags = $_eo_fl
"
        else
            _eo_dir=${_eo_obj%/*}
            if [ "$_eo_src" = 'src/unity.c' ]; then
                _eo_deps="\$(SOURCES) \$(HEADERS)"
            else
                _eo_deps="$_eo_src \$(HEADERS)"
            fi
            _eo_msg=''
            if [ -z "$OPT_V" ]; then
                _eo_msg="${TAB}@printf 'CC %s\\n' '$_eo_obj'
"
            fi
            MAKE_RULES="${MAKE_RULES}$_eo_obj: $_eo_deps
${TAB}@mkdir -p $_eo_dir
${_eo_msg}${TAB}${make_q}\$(CC_CMD) \$(ASMLIB) $_eo_fl -Isrc -c -o $_eo_obj $_eo_src
"
        fi
    fi
}

emit_prog() {
    _ep_name=$1
    _ep_var=$2
    _ep_srcs=$3
    _ep_extra=${4:-}
    _ep_objs=''
    for _s in $_ep_srcs; do
        emit_obj "$_ep_var" "$_s"
        _ep_objs="${_ep_objs:+$_ep_objs }build/obj/$_ep_var/${_s%.c}.o"
    done
    if [ -n "$_ep_extra" ]; then
        _ep_objs="$_ep_objs $_ep_extra"
    fi
    add_defined "$_ep_name"
    _ep_fl=$(ninja_escape "$(variant_flags "$_ep_var")")
    _ep_ldf=$(ninja_escape "$(variant_ldflags "$_ep_var")")
    _ep_ldl=$(ninja_escape "$(variant_ldlibs "$_ep_var")")
    if [ "$build_tool" = 'ninja' ]; then
        NINJA_EDGES="${NINJA_EDGES}build $_ep_name: link $_ep_objs
  flags = $_ep_fl
"
        if [ -n "$_ep_ldf" ]; then
            NINJA_EDGES="${NINJA_EDGES}  ldflags = $_ep_ldf
"
        fi
        if [ -n "$_ep_ldl" ]; then
            NINJA_EDGES="${NINJA_EDGES}  ldlibs = $_ep_ldl
"
        fi
    else
        _ep_mk=''
        case $_ep_name in
        */*)
            _ep_mk="${TAB}@mkdir -p ${_ep_name%/*}
"
            ;;
        esac
        _ep_msg=''
        if [ -z "$OPT_V" ]; then
            _ep_msg="${TAB}@printf 'LINK %s\\n' '$_ep_name'
"
        fi
        MAKE_RULES="${MAKE_RULES}$_ep_name: $_ep_objs
${_ep_mk}${_ep_msg}${TAB}${make_q}\$(CC_CMD) $_ep_fl${_ep_ldf:+ $_ep_ldf} -o $_ep_name $_ep_objs${_ep_ldl:+ $_ep_ldl}
"
    fi
}

fuzz_uses() {
    _fu_core='expand parser pattern arith var alias input mvsfmt util'
    case $1 in
    arith) printf '%s' 'arith util' ;;
    builtins) printf '%s' 'builtin_ext arith var alias util' ;;
    complete) printf '%s' 'complete var alias mvsfmt util' ;;
    cond) printf '%s' "cond test $_fu_core" ;;
    edit) printf '%s' 'util' ;;
    exec) printf '%s' "cond test printf builtin_ext unparse $_fu_core" ;;
    expand) printf '%s' "$_fu_core" ;;
    history) printf '%s' 'util' ;;
    interact) printf '%s' "interact edit_builtin $_fu_core" ;;
    jobs) printf '%s' 'util' ;;
    mvsfmt) printf '%s' 'mvsfmt util' ;;
    opts) printf '%s' 'util' ;;
    parser) printf '%s' 'parser unparse alias input util' ;;
    pattern) printf '%s' 'pattern util' ;;
    printf) printf '%s' 'printf util' ;;
    read) printf '%s' 'printf var alias util' ;;
    redir) printf '%s' "$_fu_core" ;;
    test) printf '%s' 'test util' ;;
    trap) printf '%s' 'trap util' ;;
    *) printf '%s' '' ;;
    esac
}

tidy_extra_flag() {
    case $1 in
    src/builtin_zos.c | src/mvsfmt.c) printf '%s' ' -DZASH_LINT_MVS' ;;
    tools/zashcheck.c) printf '%s' ' -DZASH_CHECK' ;;
    *) printf '%s' '' ;;
    esac
}

if [ "$zos" = 1 ]; then
    for _s in $asm_srcs; do
        _sb=${_s##*/}
        _sb=${_sb%.s}
        _so="build/obj/$_sb.o"
        _sl="build/obj/$_sb.lst"
        add_defined "$_so $_sl"
        if [ "$build_tool" = 'ninja' ]; then
            NINJA_EDGES="${NINJA_EDGES}build $_so | $_sl: as $_s
  listing = $_sl
"
        else
            _as_msg=''
            if [ -z "$OPT_V" ]; then
                _as_msg="${TAB}@printf 'AS %s\\n' '$_so'
"
            fi
            MAKE_RULES="${MAKE_RULES}$_so: $_s
${TAB}@mkdir -p build/obj
${_as_msg}${TAB}${make_q}as -mgoff -I CEE.SCEEMAC -aers=$_sl -o $_so $_s
$_sl: $_so
"
        fi
    done
fi

emit_prog zash release src/unity.c "$stubs"
emit_prog zashcheck release-check "$check_srcs" "$stubs"
emit_prog zashfmt release "$fmt_srcs" "$stubs"
emit_prog zash-asan asan src/unity.c
emit_prog zashcheck-asan asan-check "$check_srcs"
emit_prog zashfmt-asan asan "$fmt_srcs"
emit_prog zash-mvslint mvslint 'src/unity.c tests/tools/mvs_sim.c'
emit_prog zash-spc canary src/unity.c "$stubs"

plugins='build/plugins/prctl.so'
emit_prog build/plugins/prctl.so plugin plugins/prctl.c
if [ -n "$libzsys_inc" ]; then
    plugins="$plugins build/plugins/zsys.so"
    emit_prog build/plugins/zsys.so plugin-zsys plugins/zsys.c
fi

bench_tools=''
for _h in now cpu spawn; do
    emit_prog "build/helpers/$_h" tool "tests/tools/$_h.c"
    bench_tools="${bench_tools:+$bench_tools }build/helpers/$_h"
done

suite_tools='build/helpers/now build/helpers/test_plugin.so'
emit_prog build/helpers/test_plugin.so plugin tests/tools/test_plugin.c
for _h in runtest ptydrive fdstat simd-test; do
    emit_prog "build/helpers/$_h" tool "tests/tools/$_h.c"
    suite_tools="$suite_tools build/helpers/$_h"
done
if [ "$zos" = 1 ]; then
    emit_prog build/helpers/csi-ascii tool 'tests/tools/csi.c src/mvsfmt.c'
    emit_prog build/helpers/sleep tool tests/tools/sleep.c
    emit_prog build/helpers/mvs-record-helper tool \
        tests/tools/mvs-record-helper.c
    suite_tools="$suite_tools build/helpers/sleep build/helpers/csi-ascii"
    suite_tools="$suite_tools build/helpers/mvs-record-helper"
fi
if [ "$system" = 'Linux' ]; then
    emit_prog build/helpers/waitrace.so preload tests/tools/waitrace.c
    emit_prog build/helpers/unlinkfail.so preload tests/tools/unlinkfail.c
    suite_tools="$suite_tools build/helpers/waitrace.so build/helpers/unlinkfail.so"
fi

# zos-lint edges.
shim="$strict -D_DEFAULT_SOURCE -Itests/tools/zos-shim -include tests/tools/zos-shim/zos_shim.h"
linted=''
for _src in $sources_ws; do
    if [ "$_src" = 'src/sys_posix.c' ]; then
        continue
    fi
    _out="build/obj/lint/$_src.ok"
    add_defined "$_out"
    case $_src in
    src/sys_zos.c | src/unity.c) _lf=$(ninja_escape "$shim") ;;
    *) _lf=$(ninja_escape "$strict -DZASH_LINT_MVS") ;;
    esac
    if [ "$build_tool" = 'ninja' ]; then
        NINJA_EDGES="${NINJA_EDGES}build $_out: lint $_src
  flags = $_lf
"
    else
        _l_dir=${_out%/*}
        if [ "$_src" = 'src/unity.c' ]; then
            _l_deps="\$(SOURCES) \$(HEADERS)"
        else
            _l_deps="$_src \$(HEADERS)"
        fi
        _l_msg=''
        if [ -z "$OPT_V" ]; then
            _l_msg="${TAB}@printf 'LINT %s\\n' '$_src'
"
        fi
        MAKE_RULES="${MAKE_RULES}$_out: $_l_deps
${TAB}@mkdir -p $_l_dir
${_l_msg}${TAB}${make_q}\$(CC_CMD) $_lf -Isrc -fsyntax-only $_src && touch $_out
"
    fi
    linted="${linted:+$linted }$_out"
done

# tidy edges and compile_commands.json sources.
tidied=''
for _src in $sources_ws; do
    case $_src in
    src/unity.c | src/sys_zos.c) continue ;;
    *) tidied="${tidied:+$tidied }$_src" ;;
    esac
done
tidied="$tidied $tools_ws"
database='build/compile_commands.json'
tidy_ok=''
for _src in $tidied; do
    _out="build/obj/tidy/$_src.ok"
    add_defined "$_out"
    if [ "$build_tool" = 'ninja' ]; then
        NINJA_EDGES="${NINJA_EDGES}build $_out: tidy $_src | $headers_ws .clang-tidy $database
"
    else
        _t_dir=${_out%/*}
        _t_msg=''
        if [ -z "$OPT_V" ]; then
            _t_msg="${TAB}@printf 'TIDY %s\\n' '$_src'
"
        fi
        MAKE_RULES="${MAKE_RULES}$_out: $_src \$(HEADERS) .clang-tidy $database
${TAB}@mkdir -p $_t_dir
${_t_msg}${TAB}${make_q}\$(TIDY) -p build --quiet $_src && touch $_out
"
    fi
    tidy_ok="${tidy_ok:+$tidy_ok }$_out"
done

# fuzzers.
fuzzers=''
for _src in fuzz/*.c; do
    if [ "$_src" = 'fuzz/stubs.c' ]; then
        continue
    fi
    _name=${_src#fuzz/}
    _name=${_name%.c}
    _bin="fuzz-$_name"
    fuzzers="${fuzzers:+$fuzzers }$_bin"
    if [ "$_name" = 'zashcheck' ] || [ "$_name" = 'zashfmt' ]; then
        if [ "$_name" = 'zashcheck' ]; then
            emit_prog "$_bin" fuzztool-check "$_src $parser_srcs src/mvsfmt.c"
        else
            emit_prog "$_bin" fuzztool "$_src $parser_srcs src/mvsfmt.c"
        fi
    else
        _u=$(fuzz_uses "$_name")
        if [ -z "$_u" ]; then
            die "$_src has no entry in fuzz_uses"
        fi
        _parts="$_src"
        for _p in $_u; do
            _parts="$_parts src/$_p.c"
        done
        _parts="$_parts fuzz/stubs.c"
        emit_prog "$_bin" fuzz "$_parts"
    fi
done

# ---- configuring & running Ninja -------------------------------------------

configured=0
print_opt_line() {
    _pol_name=$1
    _pol_val=$2
    _pol_def=$3
    _pol_rem=$4
    if [ "$_pol_val" != "$_pol_def" ]; then
        printf '%s=%s\n' "$_pol_name" "$_pol_val"
        if [ "$_pol_rem" = 1 ]; then
            printf '%s=%s (from build/options)\n' "$_pol_name" "$_pol_val" >&2
        fi
    else
        printf '# %s=%s\n' "$_pol_name" "$_pol_val"
    fi
}

json_escape() {
    printf '%s' "$1" | sed 's/\\/\\\\/g; s/"/\\"/g'
}

configure() {
    if [ "$configured" = 1 ]; then
        return 0
    fi
    configured=1
    mkdir -p build || die "cannot write here"

    {
        printf '# The options of this build.  Those set, here or on the command line, stay\n'
        # shellcheck disable=SC2016
        printf '# until `./build.sh clean`; a # marks a default.\n'
        print_opt_line CC "$OPT_CC" "$def_CC" "$REM_CC"
        print_opt_line TARGET "$OPT_TARGET" "$def_TARGET" "$REM_TARGET"
        print_opt_line CPPFLAGS "$OPT_CPPFLAGS" "$def_CPPFLAGS" "$REM_CPPFLAGS"
        print_opt_line CFLAGS "$OPT_CFLAGS" "$def_CFLAGS" "$REM_CFLAGS"
        print_opt_line LDFLAGS "$OPT_LDFLAGS" "$def_LDFLAGS" "$REM_LDFLAGS"
        print_opt_line LDLIBS "$OPT_LDLIBS" "$def_LDLIBS" "$REM_LDLIBS"
    } | write_if_changed build/options

    {
        printf '[\n'
        _first=1
        _top_j=$(json_escape "$top")
        for _src in $tidied; do
            _tf=$(tidy_extra_flag "$_src")
            _cmd="$cc $strict$_tf -Isrc -c $_src"
            _cmd_j=$(json_escape "$_cmd")
            if [ "$_first" = 1 ]; then
                _first=0
            else
                printf ',\n'
            fi
            printf '{"directory": "%s", "file": "%s", "command": "%s"}' \
                "$_top_j" "$_src" "$_cmd_j"
        done
        printf '\n]\n'
    } | write_if_changed "$database"

    _cc_n=$(ninja_escape "$cc")
    _tidy_n=$(ninja_escape "$OPT_CLANG_TIDY")
    if [ "$build_tool" = 'ninja' ]; then
        {
            cat <<EOF
# Written by build.sh.
builddir = build
cc = $_cc_n
asmlib = $asmlib
tidy = $_tidy_n
rule cc
  command = \$cc \$asmlib \$flags -Isrc -MMD -MF \$out.d -c -o \$out \$in
  depfile = \$out.d
  description = CC \$out
rule link
  command = \$cc \$flags \$ldflags -o \$out \$in \$ldlibs
  description = LINK \$out
rule lint
  command = \$cc \$flags -Isrc -MMD -MF \$out.d -fsyntax-only \$in && touch \$out
  depfile = \$out.d
  description = LINT \$in
rule tidy
  command = \$tidy -p build --quiet \$in && touch \$out
  description = TIDY \$in
rule as
  command = as -mgoff -I CEE.SCEEMAC -aers=\$listing -o \$out \$in
  description = AS \$out
EOF
            printf '%s' "$NINJA_EDGES"
        } | write_if_changed build/build.ninja
    else
        _asmlib_m=$(ninja_escape "$asmlib")
        {
            cat <<EOF
.POSIX:
# Written by build.sh.
CC_CMD = $_cc_n
ASMLIB = $_asmlib_m
TIDY = $_tidy_n
HEADERS = $headers_ws
SOURCES = $sources_ws
EOF
            printf '%s' "$MAKE_RULES"
        } | write_if_changed build/Makefile
    fi
}

make_files() {
    if [ -z "${1:-}" ]; then
        return 0
    fi
    if [ "$build_tool" = 'ninja' ]; then
        if ! have "$ninja_bin" && { [ ! -x "$ninja_bin" ] || [ -d "$ninja_bin" ]; }; then
            die "no Ninja at $ninja_bin; set NINJA=PATH or NINJA=none"
        fi
    else
        if have "$OPT_MAKE"; then
            make_bin=$OPT_MAKE
        elif [ "$OPT_MAKE" = 'make' ] && [ -x /bin/make ]; then
            make_bin='/bin/make'
        else
            die "needs Ninja, samu, or POSIX make; set NINJA=PATH or MAKE=PATH"
        fi
    fi
    _cc_bin=${OPT_CC%% *}
    if ! have "$_cc_bin"; then
        die "no compiler $OPT_CC; CC=NAME names another one"
    fi
    configure
    if [ "$build_tool" = 'ninja' ]; then
        _nargs="-f build/build.ninja"
        if [ -n "$OPT_V" ]; then _nargs="$_nargs -v"; fi
        if [ -n "$OPT_JOBS" ]; then _nargs="$_nargs -j $OPT_JOBS"; fi
        # shellcheck disable=SC2086
        if ! "$ninja_bin" $_nargs $1; then
            exit 1
        fi
    else
        # shellcheck disable=SC2086
        if ! "$make_bin" -f build/Makefile $1; then
            exit 1
        fi
    fi
}

# ---- tasks -----------------------------------------------------------------

suite_command() {
    _sc_sh=$1
    _sc_env=${2:-}
    _sc_hp=$(q "$top/build/helpers")
    # shellcheck disable=SC2016
    printf '%sPATH=%s:"$PATH" ./build/helpers/runtest %s' \
        "${_sc_env:+$_sc_env }" "$_sc_hp" "$_sc_sh"
}

run_suite() {
    run "$(suite_command "$1" "${2:-}")"
}

checked_zos() {
    _cz_sh=$1
    shift
    run "rm -rf build/dump && mkdir -p build/dump"
    _cz_ok=1
    while [ $# -ge 2 ]; do
        _cz_opts=$1
        _cz_skip=$2
        shift 2
        _cz_dt=$(q "$top/build/dump")
        _cz_sk=$(q "$_cz_skip")
        if ! attempt "$(suite_command "$_cz_sh" \
            "_CEE_RUNOPTS='TRAP(ON),TERMTHDACT(UADUMP),$_cz_opts' _CEE_DMPTARG=$_cz_dt ZASH_TEST_SKIP=$_cz_sk")"; then
            _cz_ok=0
        fi
    done
    for _dump in build/dump/*; do
        [ -f "$_dump" ] || continue
        if ! grep -q "Normal termination occurred" "$_dump"; then
            printf 'dump of a crash: %s\n' "$_dump"
        fi
    done
    if [ "$_cz_ok" != 1 ]; then
        die "the suite failed"
    fi
}

task_needs() {
    case $1 in
    all) printf '%s' "$programs $plugins" ;;
    plugins) printf '%s' "$plugins" ;;
    check) printf '%s' "$programs $plugins $suite_tools" ;;
    conform) printf '%s' 'zash' ;;
    bench) printf '%s' "zash $bench_tools" ;;
    asan) printf '%s' "zash-asan zashcheck-asan zashfmt-asan $plugins $suite_tools" ;;
    mvs-paths-linux-asan) printf '%s' "zash-mvslint zashcheck-asan zashfmt-asan $plugins $suite_tools" ;;
    valgrind) printf '%s' "$programs $plugins $suite_tools" ;;
    zos-lint) printf '%s' "$linted" ;;
    fuzz) printf '%s' "$fuzzers" ;;
    tidy) printf '%s' "$tidy_ok" ;;
    zos-dasm | zos-dasmcheck | zos-thunkcheck | zos-storage)
        if [ "$zos" = 1 ]; then printf '%s' 'zash'; fi ;;
    zos-heapcheck | zos-leakcheck)
        if [ "$zos" = 1 ]; then printf '%s' "$programs $plugins $suite_tools"; fi ;;
    zos-stackcheck)
        if [ "$zos" = 1 ]; then printf '%s' "zash-spc $plugins $suite_tools"; fi ;;
    install) printf '%s' "$programs $plugins" ;;
    coverage | prove | format | format-check | compdb | doc | docs | man | dist | rpm | deb | clean | usage | help)
        printf '%s' '' ;;
    *) return 1 ;;
    esac
}

is_task() {
    task_needs "$1" >/dev/null 2>&1
}

do_reference() {
    run "mkdir -p build/docs && rm -rf build/docs/html build/docs/latex"
    run "doxygen Doxyfile"
    if ! have pdflatex; then
        printf 'no pdflatex: build/docs/html only\n'
        return 0
    fi
    run "make -C build/docs/latex >build/docs/latex.log 2>&1"
    run "cp build/docs/latex/refman.pdf build/docs/zash-reference.pdf"
}

do_page() {
    _dp_name=$1
    _dp_browser=$2
    _dp_base="build/docs/$_dp_name"
    awk '
        !done && $0 == "<p align=\"center\">" {
            skip = 1
            print "<p align=\"center\"><img src=\"docs/zash-logo.svg\" alt=\"zash\" width=\"128\"></p>"
            next
        }
        skip && $0 == "</p>" { skip = 0; done = 1; next }
        skip { next }
        { print }
    ' "$_dp_name.md" >"$_dp_base.md"
    run "pandoc -s -f markdown --embed-resources --resource-path=. --metadata pagetitle='zash $_dp_name' --css docs/style.css -o $_dp_base.html $_dp_base.md"
    if [ -z "$_dp_browser" ]; then
        printf 'no browser: %s.html only\n' "$_dp_base"
        return 0
    fi
    _dp_brq=$(q "$_dp_browser")
    _dp_pdf=$(q "$top/$_dp_base.pdf")
    _dp_url=$(q "file://$top/$_dp_base.html")
    run "$_dp_brq --headless --disable-gpu --no-sandbox --no-pdf-header-footer --user-data-dir=build/docs/.chrome --print-to-pdf=$_dp_pdf $_dp_url >/dev/null 2>&1"
}

run_task() {
    case $1 in
    all | plugins) ;;
    check) run_suite ./zash ;;
    conform)
        run "sh tests/conformance/fetch-freebsd.sh"
        run "sh tests/conformance/freebsd.sh ./zash"
        ;;
    bench)
        _tq=$(q "$top/zash")
        run "./zash bench/run.sh $_tq"
        run "./zash bench/startup.sh $_tq"
        ;;
    asan)
        _zc=$(q "$top/zashcheck-asan")
        _zf=$(q "$top/zashfmt-asan")
        run_suite ./zash-asan \
            "ASAN_OPTIONS=detect_leaks=1:abort_on_error=0 ZASH_TEST_SKIP=perf/startup ZASHCHECK=$_zc ZASHFMT=$_zf"
        ;;
    mvs-paths-linux-asan)
        _zc=$(q "$top/zashcheck-asan")
        _zf=$(q "$top/zashfmt-asan")
        run_suite ./zash-mvslint \
            "ASAN_OPTIONS=detect_leaks=1 ZASH_TEST_SKIP=perf/startup ZASHCHECK=$_zc ZASHFMT=$_zf"
        ;;
    valgrind)
        # Valgrind makes posix_spawn()'s child a plain fork, so the shell never
        # learns why an exec failed: tests that need the reason are skipped.
        run_suite ./zash \
            "ZASH_TEST_WRAP='valgrind -q --error-exitcode=99 --trace-children=no --leak-check=full --errors-for-leak-kinds=definite' ZASH_TEST_SKIP='posix/execfail zash/known-records posix/cmdsub-stderr posix/shell-startup-input scripts/library zash/ulimit zash/diag-bound zash/subshell-script-fd proc/notfound perf/startup'"
        ;;
    coverage)
        run "rm -rf cov && mkdir cov"
        run "$cc $strict -O0 --coverage -DZASH_COVERAGE -o cov/zash src/unity.c"
        if ! attempt "sh tests/run.sh cov/zash"; then
            printf 'some tests failed\n'
        fi
        run "llvm-cov gcov -o cov cov/zash-*.gcda >cov/gcov.log 2>&1 && mv *.gcov cov/"
        awk '
            /^File .src\// { f = $2; gsub(/'"'"'/, "", f); next }
            f && /^Lines executed:/ {
                split($2, a, ":")
                printf "%-24s %7s of %s\n", f, a[2], $4
                f = ""
            }
        ' cov/gcov.log
        ;;
    zos-lint)
        for _src in $sources_ws; do
            if [ "$_src" = 'src/unity.c' ]; then
                continue
            fi
            _base=${_src##*/}
            if ! grep -q "#include \"$_base\"" src/unity.c; then
                die "src/unity.c does not include $_base"
            fi
        done
        _ccq=$(q "$cc")
        run "CC=$_ccq sh ci/check-linkage.sh"
        ;;
    fuzz)
        run "printf '%s' $(q "$fuzzers") | tr ' ' '\\n' | xargs -P $OPT_FUZZJOBS -I '{}' sh fuzz/run.sh '{}' $OPT_FUZZTIME"
        ;;
    prove)
        _eq=$(q "$OPT_ESBMC")
        run "ESBMC=$_eq python3 formal/run.py -j $OPT_PROOFJOBS"
        ;;
    format)
        run "$OPT_CLANG_FORMAT -i $sources_ws $plugins_ws $headers_ws $tools_ws"
        ;;
    format-check)
        run "$OPT_CLANG_FORMAT --dry-run --Werror $sources_ws $plugins_ws $headers_ws $tools_ws"
        ;;
    tidy) ;;
    compdb) configure ;;
    zos-dasm)
        [ "$zos" = 1 ] || die "zos-dasm needs z/OS"
        run "./zash tools/dasm.sh ./zash build/dasm"
        ;;
    zos-dasmcheck)
        [ "$zos" = 1 ] || die "zos-dasmcheck needs z/OS"
        run "./zash tools/dasm.sh ./zash build/dasm"
        run "./zash tools/dasm-check.sh build/dasm/zash.s"
        ;;
    zos-thunkcheck)
        [ "$zos" = 1 ] || die "zos-thunkcheck needs z/OS"
        for _sl in $stub_listings; do
            [ -f "$_sl" ] || die "missing $_sl"
            awk -v file="$_sl" '
                index($0, " ST    R0,4(,R13)") || index($0, " STG   R0,F4BACK(,R13)") { at["back"] = NR; print }
                index($0, " ST    R0,8(,R13)") || index($0, " STG   R0,F4FWD(,R13)") { at["forward"] = NR; print }
                index($0, " STG   R4,SAVSTACK") { at["save"] = NR; print }
                index($0, " BASR  R14,R15") { at["call"] = NR; print }
                index($0, " LG    R4,SAVSTACK") { at["reload"] = NR; print }
                index($0, " MVGHI SAVSTACK") { at["clear"] = NR; print }
                END {
                    pairs[1] = "back call"
                    pairs[2] = "forward call"
                    pairs[3] = "save call"
                    pairs[4] = "call reload"
                    pairs[5] = "reload clear"
                    for (i = 1; i <= 5; i++) {
                        split(pairs[i], p, " ")
                        a = at[p[1]]
                        b = at[p[2]]
                        if (!(a && b && a < b)) {
                            printf "build.sh: FAIL (%s): no %s before %s\n", file, p[1], p[2] > "/dev/stderr"
                            exit 1
                        }
                    }
                    printf "PASS (%s) save chain terminated, SAVSTACK set around the call\n", file
                }
            ' "$_sl" || exit 1
        done
        ;;
    zos-heapcheck)
        [ "$zos" = 1 ] || die "zos-heapcheck needs z/OS"
        checked_zos ./zash \
            "HEAPCHK(ON) HEAPPOOLS(OFF) HEAPPOOLS64(OFF) STORAGE(FE,DE,NONE)" "scripts/bigdata zos/tag-chars" \
            "HEAPZONES(32,ABEND,32,ABEND)" ""
        ;;
    zos-stackcheck)
        [ "$zos" = 1 ] || die "zos-stackcheck needs z/OS"
        checked_zos ./zash-spc \
            "HEAPCHK(ON) HEAPPOOLS(OFF) HEAPPOOLS64(OFF) STORAGE(FE,DE,NONE)" "scripts/bigdata zos/tag-chars"
        ;;
    zos-leakcheck)
        [ "$zos" = 1 ] || die "zos-leakcheck needs z/OS"
        run "rm -rf build/leaks && mkdir -p build/leaks"
        _lq=$(q "$top/build/leaks")
        run_suite ./zash "_CEE_RUNOPTS='HEAPCHK(ON,0,0,16,0)' _CEE_DMPTARG=$_lq ZASH_TEST_SKIP=zash/limits"
        _cnt=0
        for _lf in build/leaks/*; do
            [ -e "$_lf" ] && _cnt=$((_cnt + 1))
        done
        printf 'reports in build/leaks: %s\n' "$_cnt"
        ;;
    zos-storage)
        [ "$zos" = 1 ] || die "zos-storage needs z/OS"
        run "sh bench/storage.sh ./zash build/storage"
        ;;
    doc) do_reference ;;
    docs)
        do_reference
        _br=$OPT_CHROME
        if [ -z "$_br" ]; then
            _br=$(command -v google-chrome || command -v chromium || command -v chromium-browser || true)
        fi
        do_page README "$_br"
        do_page DESIGN "$_br"
        ;;
    man)
        run "groff -mdoc -Tutf8 -ww -z $manuals_ws"
        ;;
    install)
        _bin=$(q "$OPT_DESTDIR$OPT_BINDIR")
        _pdir=$(q "$OPT_DESTDIR$OPT_LIBDIR/zash")
        _inc=$(q "$OPT_DESTDIR$OPT_INCLUDEDIR/zash")
        _man="$OPT_DESTDIR$OPT_MANDIR"
        _man1=$(q "$_man/man1")
        _etc=$(q "$OPT_DESTDIR$OPT_SYSCONFDIR")
        _skel=$(q "$OPT_DESTDIR$OPT_SYSCONFDIR/skel")
        run "mkdir -p $_bin $_pdir $_inc $_man1 $_etc $_skel"
        run "cp $programs $_bin"
        run "cp $plugins $_pdir"
        run "cp include/zash_builtin.h $_inc/builtin.h"
        run "cp $manuals_ws $_man1"
        run "[ -f $_etc/zashrc ] || cp packaging/zashrc $_etc/zashrc"
        run "[ -f $_skel/.zashrc ] || cp packaging/skel.zashrc $_skel/.zashrc"
        run "[ -f $_skel/.profile ] || cp packaging/skel.profile $_skel/.profile"
        if [ "$zos" = 1 ]; then
            run "chtag -tc ISO8859-1 $_etc/zashrc $_skel/.zashrc $_skel/.profile"
            run "mkdir -p $(q "$_man/cat1")"
            for _m in $manuals_ws; do
                _mn=${_m##*/}
                _m1=$(q "$_man/man1/$_mn")
                _cat=$(q "$_man/cat1/$_mn")
                run "chtag -tc ISO8859-1 $_m1"
                run ": >$_cat && chtag -tc ISO8859-1 $_cat"
                if ! attempt "groff -mdoc -Tascii -P-cbo $_m 2>/dev/null >$_cat && [ -s $_cat ]"; then
                    run "rm -f $_cat"
                    printf 'groff cannot format %s: not in cat1/\n' "$_m"
                fi
            done
        fi
        ;;
    dist)
        _ver=$(sed -n 's/^#define ZASH_VERSION "\([^"]*\)"$/\1/p' src/shell.h)
        run "mkdir -p build && git archive --format=tar.gz --prefix=zash-$_ver/ -o build/zash-$_ver.tar.gz HEAD"
        ;;
    rpm) run "sh packaging/rpm/build.sh" ;;
    deb) run "sh packaging/deb/build.sh" ;;
    clean)
        run "rm -rf build cov tests/out fuzz/corpus"
        run "rm -f *.o src/*.o *.txt zash* fuzz-*"
        ;;
    usage) print_usage ;;
    help) print_help ;;
    *) die "no task $1" ;;
    esac
}

# ---- main ------------------------------------------------------------------

for _g in $goals; do
    if ! is_task "$_g" && ! is_defined "$_g"; then
        die "no target $_g; './build.sh --help' lists them"
    fi
done

files=''
for _g in $goals; do
    if is_task "$_g"; then
        _needs=$(task_needs "$_g")
        make_files "${files:+$files }$_needs"
        files=''
        run_task "$_g"
    else
        files="${files:+$files }$_g"
    fi
done
make_files "$files"

if [ "$easy" = 1 ]; then
    printf 'Built zash, zashcheck, zashfmt.  Next: ./build.sh check, ./build.sh install, or ./build.sh --help.\n'
fi
