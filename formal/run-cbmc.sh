#!/bin/sh
# Run CBMC bounded model checking on pure, setjmp-free zash modules.
#
# Production sources use pure C23 ([[nodiscard]], [[noreturn]], [[fallthrough]],
# nullptr, constexpr, fixed-underlying-type enums).  CBMC 5.95's built-in
# front-end does not yet accept C23 attribute brackets, so we preprocess each
# translation unit with $CC -E and strip only those C23 tokens into a temp .i
# file while preserving #line directives.
set -eu

CBMC=${CBMC:-cbmc}
# Use gcc -E rather than clang -E: CBMC's C front-end expects GCC's glibc
# floatn/builtin macros when parsing preprocessed .i files.
CPP=${CBMC_CPP:-gcc}
CBMCFLAGS="--bounds-check --pointer-check --div-by-zero-check \
    --signed-overflow-check --pointer-overflow-check --undefined-shift-check \
    --slice-formula --stop-on-fail"

base=${TMPDIR:-${RUNNER_TEMP:-$HOME/tmp}}
mkdir -p "$base"
work=$(mktemp -d "$base/zash-cbmc.XXXXXX")
trap 'rm -rf "$work"' EXIT

prep() {
    src=$1
    out=$2
    shift 2
    "$CPP" -E -D__CPROVER__ -D__NO_CTYPE -D'nullptr=((void *)0)' \
        -Isrc "$@" "$src" \
        | sed -E \
            -e 's/\[\[nodiscard\]\]//g' \
            -e 's/\[\[noreturn\]\]//g' \
            -e 's/\[\[fallthrough\]\]//g' \
            -e 's/\benum([[:space:]]+[A-Za-z_][A-Za-z0-9_]*)?[[:space:]]*:[[:space:]]*[A-Za-z_][A-Za-z0-9_ ]*\{/enum\1 {/g' \
            -e 's/^constexpr[[:space:]]+unsigned[[:space:]]+([A-Za-z_][A-Za-z0-9_]*)[[:space:]]*=[[:space:]]*([0-9]+);/enum { \1 = \2 };/' \
            -e 's/\bconstexpr\b/const/g' \
        > "$out"
}

run_case() {
    name=$1
    unwind=$2
    harness=$3
    target=$4
    shift 4
    echo "=== CBMC: $name (unwind=$unwind) ==="
    prep "$harness" "$work/${name}_h.i" "$@"
    prep "$target"  "$work/${name}_t.i" "$@"
    # shellcheck disable=SC2086
    timeout 60 "$CBMC" $CBMCFLAGS --unwind "$unwind" $CBMC_EXTRA \
        "$work/${name}_h.i" "$work/${name}_t.i"
}

CBMC_EXTRA=
run_case util    24 formal/cbmc_util.c    src/util.c    -D_XOPEN_SOURCE=700
run_case mvsfmt  26 formal/cbmc_mvsfmt.c  src/mvsfmt.c
CBMC_EXTRA="--unwindset pat_match_range:2,ext_group_scan:2,ext_plus_scan:2,match_ext_branches:2,match_ext_plus:2"
run_case pattern  5 formal/cbmc_pattern.c src/pattern.c -D_XOPEN_SOURCE=700
