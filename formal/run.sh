#!/bin/sh
# Prove properties of small functions with ESBMC, for every input up to a
# size.  usage: run.sh [-j N] [NAME...]
#   -j N   run N at once
#   NAME   only these proofs (default all)
#
# A proof is a function check_NAME in formal/FILE.c.  It is run twice:
#
# 1. With ESBMC's checks for undefined behaviour.  A loop that needs more
#    rounds than the bound given here fails the proof (ESBMC's unwinding
#    assertions, on unless turned off).
# 2. For the REACH() marks (proof.h), each of which has to be reached.
set -eu

ESBMC=${ESBMC:-esbmc}
# Named, since ESBMC's own default is whichever solver it was built with:
# with Z3 alone, five of these proofs have no answer after 300 s that
# Bitwuzla gives in 25 s or less.
SOLVER=${SOLVER:-bitwuzla}
LIMIT=${PROOF_LIMIT:-300} # seconds for one run
OPTIONS="--$SOLVER --std c23 -D_XOPEN_SOURCE=700 -D_DEFAULT_SOURCE -Isrc --quiet"
CHECKS="--overflow-check --ub-shift-check"

if ! solvers=$("$ESBMC" --list-solvers 2>&1); then
    echo "run.sh: cannot run $ESBMC" >&2
    exit 2
fi
if ! printf '%s\n' "$solvers" | grep '^Available solvers' |
    grep -qw -- "$SOLVER"; then
    echo "run.sh: $ESBMC was built without the solver $SOLVER" \
        "(SOLVER=z3 uses another)" >&2
    exit 2
fi

base=${TMPDIR:-${RUNNER_TEMP:-$HOME/tmp}}
mkdir -p "$base"
work=$(mktemp -d "$base/zash-proof.XXXXXX")
trap 'rm -rf "$work"' EXIT

jobs=1
if [ "${1:-}" = -j ]; then
    jobs=$2
    shift 2
fi
wanted=" $* "
listing=false
[ $# = 0 ] && listing=true
failed=0
ran=0

# One run of ESBMC: run_esbmc FILE NAME UNWIND [OPTION...]
run_esbmc() {
    source=$1
    proof=$2
    bound=$3
    shift 3
    # shellcheck disable=SC2086
    timeout "$LIMIT" "$ESBMC" $OPTIONS $flags "$@" --unwind "$bound" \
        --unwindsetname "$loops" --function "check_$proof" \
        "formal/$source.c" >"$work/log" 2>&1
}

prove_one() {
    # shellcheck disable=SC2086
    if ! run_esbmc "$1" "$2" "$3" $CHECKS ||
        ! grep -q '^VERIFICATION SUCCESSFUL' "$work/log"; then
        echo "FAIL $1/$2"
        if grep -q '^VERIFICATION FAILED' "$work/log"; then
            grep -A 4 '^Violated property' "$work/log" | head -8
        else
            echo "    no answer in $LIMIT s, or not something ESBMC can read:"
            { grep -i 'error' "$work/log" || tail -4 "$work/log"; } | head -4
        fi
        return 1
    fi
    run_esbmc "$1" "$2" "$3" -DZASH_REACH --multi-property \
        --no-standard-checks || :
    cp "$work/log" "$work/reach"
    if ! grep -q '^VERIFICATION' "$work/reach"; then
        echo "FAIL $1/$2: no answer in $LIMIT s on whether it gets where it should"
        return 1
    fi
    missed=$(sed -n 's/.*PASSED.*\(reach: .*\)/\1/p' "$work/reach")
    if [ -n "$missed" ] || ! grep -q 'FAILED.*reach: ' "$work/reach"; then
        echo "FAIL $1/$2: it does not get where it should"
        printf '%s\n' "$missed"
        return 1
    fi
}

# prove FILE UNWIND NAME...: the proofs of formal/FILE.c that need no more
# than UNWIND - 1 rounds of any loop, but for the loops in $loops, which have
# bounds of their own (function:loop:bound).  $flags goes to ESBMC.
prove() {
    file=$1
    unwind=$2
    shift 2
    for name in "$@"; do
        if $listing; then
            echo "$name"
            continue
        fi
        case $wanted in *" $name "*) ;; *) continue ;; esac
        ran=$((ran + 1))
        start=$(date +%s)
        if prove_one "$file" "$name" "$unwind"; then
            echo "ok   $file/$name ($(($(date +%s) - start)) s)"
        else
            failed=$((failed + 1))
        fi
    done
}

# strchr() is mostly used on a constant set, longer than what is proved.
STRCHR=strchr:0:66

# The slow ones come first, so that none is left to run alone at the end.
all() {
    flags=
    loops=$STRCHR
    prove history 12 hx_words
    prove printf 12 out_escaped
    prove pattern 8 find_extglob_end
    prove util 5 strbuf arena_release
    prove arith 25 scan_decimal
    prove arith 10 scan_base

    prove util 5 sb_reserve arena_grow arena_alloc arena_grow_empty
    prove util 24 checked_math fmt_int is_name
    prove arith 65 power
    prove arith 2 operators
    prove interact 34 esc_seq
    prove pattern 14 in_class
    prove pattern 8 match_bracket
    prove pattern 12 has_meta
    prove vector 17 vec_find_set16
    prove vector 8 vec_find vec_has_pair vec_memeq_case vec_memmem
    prove parser 8 read_escape_digits read_ansi_quoted
    prove parser 10 new_param
    prove parser 17 cond_ops
    prove expand 8 find_first_last trim_literal substr_bounds
    prove printf 12 read_number
    prove printf 25 put_int_bits put_int_dec
    prove edit 16 edit_swap_words edit_case edit_move edit_insert \
        edit_limit edit_yank edit_erase edit_delete edit_kill_end \
        edit_kill_start edit_kill_word edit_kill_next edit_blanks \
        edit_swap_chars edit_last_word edit_history

    prove mvsfmt 16 mvs_split mvs_name
    loops=$STRCHR,csi_parse:0:3
    prove mvsfmt 46 csi_parse csi_long
    loops=$STRCHR,tiot_parse:0:4,pds_parse_block:0:7
    prove mvsfmt 11 pds_block_end pds_block tiot_parse
    loops=$STRCHR

    flags='-Itests/tools/zos-shim
        --include-file tests/tools/zos-shim/zos_shim.h'
    prove sys_zos 26 le_size
}

if $listing; then
    status=0
    all >"$work/names"
    xargs -P "$jobs" -n 1 sh "$0" <"$work/names" || status=1
    echo "proofs: $(wc -l <"$work/names"), $([ $status = 0 ] && echo "all hold" || echo "NOT all hold")"
    exit $status
fi
all
[ "$ran" -gt 0 ] || { echo "run.sh: no proof named$wanted" >&2; exit 2; }
[ "$failed" = 0 ]
