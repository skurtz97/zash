#!/usr/bin/env zash
# Check ASMDASM disassembly of zash's C code (build/dasm/zash.s) for vector
# regressions: unexpected millicoded SRST/CLST loops, missing vector
# instructions, or instructions newer than IBM z15.
#
#   zash tools/dasm-check.sh [ASMFILE]
#
# Thresholds may be overridden via environment variables:
#   MIN_VEC   minimum vector instruction count (default 1000)
#   MAX_SRST  maximum SRST count (default 2)
#   MAX_CLST  maximum CLST count (default 1)
set -eu

asm=${1:-build/dasm/zash.s}
min_vec=${MIN_VEC:-1000}
max_srst=${MAX_SRST:-2}
max_clst=${MAX_CLST:-1}

[ -f "$asm" ] || {
    echo "dasm-check: $asm: no such file (run 'lua build.lua zos-dasm')" >&2
    exit 2
}

awk -v min_vec="$min_vec" -v max_srst="$max_srst" -v max_clst="$max_clst" '
BEGIN {
    vec = 0
    srst = 0
    clst = 0
    post_z15 = 0
}
/^\*/ || /^[[:space:]]*$/ { next }
{
    # ASMDASM lines: optional label starting in column 1, then mnemonic.
    if (substr($0, 1, 1) == " ")
        op = $1
    else
        op = $2
    if (op == "SRST" || op == "SRSTU")
        srst++
    else if (op == "CLST")
        clst++
    else if (op == "NNPA" || op == "VEVAL")
        post_z15++
    else if (op ~ /^V[A-Z0-9]{1,6}$/ && op != "VCON")
        vec++
}
END {
    printf "dasm-check: vec=%d srst=%d clst=%d post_z15=%d\n",
        vec, srst, clst, post_z15
    ok = 1
    if (vec < min_vec) {
        printf "FAIL: vector instructions %d < %d\n", vec, min_vec > "/dev/stderr"
        ok = 0
    }
    if (srst > max_srst) {
        printf "FAIL: SRST count %d > %d\n", srst, max_srst > "/dev/stderr"
        ok = 0
    }
    if (clst > max_clst) {
        printf "FAIL: CLST count %d > %d\n", clst, max_clst > "/dev/stderr"
        ok = 0
    }
    if (post_z15 > 0) {
        printf "FAIL: found %d post-z15 instructions (NNPA/VEVAL)\n",
            post_z15 > "/dev/stderr"
        ok = 0
    }
    exit ok ? 0 : 1
}
' "$asm"
