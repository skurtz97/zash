#!/bin/sh
# A small build driver, the kind that lives in a repository's tools/
# directory: parse options with getopts, read a dependency file, order
# the targets with a recursive depth-first walk, build each level in
# parallel batches of -j jobs, then edit three sources and build again
# so that only what depends on them is rebuilt.
#
# Exercises getopts, functions with recursion through positional
# parameters, eval'd tables, background subshells and wait, traps,
# cksum and cat per target, and redirections in loops.
set -u
set -- -j 4 -v -o out all
jobs=1 verbose=0 outdir=build
while getopts j:vo: opt; do
    case $opt in
    j) jobs=$OPTARG ;;
    v) verbose=1 ;;
    o) outdir=$OPTARG ;;
    *) echo "usage: build [-j n] [-v] [-o dir] target..." >&2; exit 2 ;;
    esac
done
shift $((OPTIND - 1))
trap 'rm -rf src "$outdir" deps.mk build.log' EXIT
mkdir -p src "$outdir"
exec 4>build.log

# 48 modules: modN depends on mod(N/2) and mod(N/3), as libraries tend
# to depend on a few lower layers.
n=48
i=1
: >deps.mk
while [ $i -le $n ]; do
    {
        echo "/* module $i */"
        j=0
        while [ $j -lt $((i % 7 + 3)) ]; do
            echo "int f${i}_$j(int x) { return x * $j + $i; }"
            j=$((j + 1))
        done
    } >"src/mod$i.c"
    d=
    [ $i -gt 1 ] && d="mod$((i / 2))"
    [ $i -gt 2 ] && [ $((i / 3)) -ne $((i / 2)) ] && d="$d mod$((i / 3))"
    echo "mod$i:$d" >>deps.mk
    i=$((i + 1))
done

all=
while IFS=: read -r t d; do
    eval "deps_$t=\$d"
    all="$all $t"
done <deps.mk

order=
maxlev=0
# Depth-first: deps first, then the target.  The target rides at the
# end of the positional parameters, which every call keeps for itself.
visit() {
    eval "s=\${seen_$1:-}"
    case $s in
    done) return 0 ;;
    busy) echo "cycle at $1" >&2; return 1 ;;
    esac
    eval "seen_$1=busy"
    eval "d=\$deps_$1"
    eval "set -- $d $1"
    while [ $# -gt 1 ]; do
        visit "$1" || return 1
        shift
    done
    # The calls above reuse every global, so read the deps again.
    eval "d=\$deps_$1"
    eval "set -- $d $1"
    lev=0
    while [ $# -gt 1 ]; do
        eval "l=\$lev_$1"
        [ "$l" -ge "$lev" ] && lev=$((l + 1))
        shift
    done
    eval "seen_$1=done lev_$1=$lev"
    [ "$lev" -gt "$maxlev" ] && maxlev=$lev
    order="$order $1"
}
eval "set -- $all"
for t do
    visit "$t" || exit 1
done

# One target: its signature is the checksum of its source plus its
# dependencies' signatures; it is rebuilt when the signature changes.
build_one() {
    t=$1
    eval "d=\$deps_$t"
    sig=$(cksum <"src/$t.c")
    # ksh88 under set -u rejects "for x do" with no parameters.
    if [ -n "$d" ]; then
        eval "set -- $d"
        for dep do
            sig="$sig $(cat "$outdir/$dep.sig")"
        done
    fi
    sig=$(printf '%s\n' "$sig" | cksum)
    if [ -f "$outdir/$t.sig" ] && [ "$(cat "$outdir/$t.sig")" = "$sig" ]; then
        return 0
    fi
    sed 's/return x/return 1 + x/' "src/$t.c" >"$outdir/$t.o"
    printf '%s\n' "$sig" >"$outdir/$t.sig"
    : >"$outdir/$t.built"
}

# Build level by level, at most $jobs at a time; a level waits for the
# one below it.
build_all() {
    ls "$outdir" | grep '\.built$' | (cd "$outdir" && xargs rm -f)
    lev=0
    while [ $lev -le $maxlev ]; do
        running=0
        eval "set -- $order"
        for t do
            eval "l=\$lev_$t"
            [ "$l" -eq "$lev" ] || continue
            [ "$verbose" -eq 1 ] && echo "level $lev: $t" >&4
            build_one "$t" &
            running=$((running + 1))
            if [ $running -ge "$jobs" ]; then
                wait
                running=0
            fi
        done
        wait
        lev=$((lev + 1))
    done
    built=$(ls "$outdir" | grep -c '\.built$')
}

build_all
first=$built
for m in mod13 mod29 mod40; do
    echo "int patched_$m(void) { return 0; }" >>"src/$m.c"
done
build_all
second=$built
build_all
third=$built

objs=0
lines=0
for o in "$outdir"/*.o; do
    objs=$((objs + 1))
    l=$(wc -l <"$o")
    lines=$((lines + l))
done
logged=$(wc -l <build.log)
printf 'targets %d in %d levels, -j %d\n' "$objs" $((maxlev + 1)) "$jobs"
printf 'clean build %d, after 3 edits %d, no-op %d\n' "$first" "$second" "$third"
printf 'object lines %d, log lines %d\n' "$lines" $((logged))
printf 'order:%s\n' "$order"
