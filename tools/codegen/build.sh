#!/usr/bin/env zash
# Build the release zash and keep what the compiler did with every source
# file, for tools/codegen.c to read.  z/OS only.
#
#   zash tools/codegen/build.sh [-r REV] DIR [calls]
#
# Builds this tree, or commit REV in a worktree that is removed again.
# For each file of ZOSSRC, in link order, DIR gets
#
#   NN-name.lst       the compiler's listing: offset, object code, assembly
#   NN-name.opt.yaml  its optimisation record (-fsave-optimization-record)
#   NN-name.s         the same code with source lines (-S -g1)
#
# and for the program as a whole
#
#   zash, zash.map    linked from those objects, and AMBLIST's map of it
#   sources, src/     the files in order, and a copy of them
#   about             the commit, the compiler and its flags
#
# The files are compiled one by one, although zash ships as a unity build:
# the listing formatter runs out of memory on the whole shell.  So calls
# from one file to another are not inlined here as they are in `make zos`.
#
# Neither the record nor -g1 changes an instruction; codegen compares the
# two compilations and stops if they differ.
#
# With `calls`, the build is zash with a counter at the entry of every
# function that is left after inlining (calls.c), for bench.sh.  It has no
# remarks and no source lines.
#
# How to compile is asked of the tree's own Makefile, so an older commit
# is built as that commit says.  A DIR that is already up to date, judged
# by the content of the sources, is left as it is.
set -eu

usage() {
    echo 'usage: build.sh [-r REV] DIR [calls]' >&2
    exit 2
}
rev=
while getopts r: o; do
    case $o in
    r) rev=$OPTARG ;;
    *) usage ;;
    esac
done
shift $((OPTIND - 1))
[ $# -ge 1 ] || usage
if [ "$(uname -s)" != OS/390 ]; then
    echo 'build.sh: needs z/OS: ibm-clang writes the listings' >&2
    exit 2
fi
here=$(cd "$(dirname "$0")" && pwd)
tree=$(cd "$here/../.." && pwd)
mkdir -p "$1"
out=$(cd "$1" && pwd)
mode=${2:-}
make=${MAKE:-make}

cd "$tree"
if [ -n "$rev" ]; then
    commit=$(git rev-parse --short "$rev^{commit}")
    git worktree prune
    rm -rf "$out/tree"
    trap 'cd "$tree" && git worktree remove --force "$out/tree"' EXIT
    git worktree add -q --detach "$out/tree" "$commit"
    cd "$out/tree"
else
    commit=$(git rev-parse --short HEAD 2>/dev/null || echo unknown)
    [ -z "$(git status --porcelain -- src Makefile 2>/dev/null)" ] ||
        commit="$commit and changes"
fi

{
    cat Makefile
    printf 'codegen-vars:\n'
    for v in ZCC ZLISTFMT ZCPPFLAGS ZCFLAGS ZOSSRC LDLIBS; do
        printf "\t@echo '%s=\$(%s)'\n" "$v" "$v"
    done
} >"$out/vars.mk"
$make -f "$out/vars.mk" codegen-vars >"$out/vars" 2>"$out/vars.err" || {
    cat "$out/vars.err" >&2
    exit 1
}
var() { sed -n "s/^$1=//p" "$out/vars"; }
cc=$(var ZCC)
fmt=$(var ZLISTFMT)
flags="$(var ZCPPFLAGS) $(var ZCFLAGS)"
srcs=$(var ZOSSRC)
libs=$(var LDLIBS)
rm -f "$out/vars.mk" "$out/vars" "$out/vars.err"

{
    echo "$mode $cc $flags"
    $cc --version
    cksum $srcs src/*.h src/zos_os31.[sS]
    (cd "$here" && cksum build.sh calls.c)
} >"$out/stamp.new"
if [ -f "$out/stamp" ] && cmp -s "$out/stamp" "$out/stamp.new"; then
    rm -f "$out/stamp.new"
    exit 0
fi
rm -rf "$out"/stamp "$out"/[0-9]* "$out/src" "$out/sources" "$out/zash" \
    "$out/calls-run"
$make src/zos_os31.o >"$out/thunk.log" 2>&1 || {
    cat "$out/thunk.log" >&2
    exit 1
}
rm -f "$out/thunk.log"

# The two compilations of a file run side by side, the files one after
# the other: an account's process limit can be low.
n=0
objs=
for f in $srcs; do
    n=$((n + 1))
    b=$(printf '%02d' "$n")-$(basename "$f" .c)
    echo "$b $f" >>"$out/sources"
    b=$out/$b
    objs="$objs $b.o"
    list="-mzos-listing=json -mzos-listing-file-name=$b.json"
    if [ "$mode" = calls ]; then
        $cc $flags -finstrument-functions-after-inlining $list -c "$f" -o "$b.o"
    else
        $cc $flags -w -g1 -S "$f" -o "$b.s" &
        asm=$!
        $cc $flags -fsave-optimization-record \
            -foptimization-record-file="$b.opt.yaml" $list \
            -c "$f" -o "$b.o" || {
                wait
                exit 1
            }
        wait "$asm"
    fi
    $fmt -o "$b.lst" "$b.json"
    rm -f "$b.json"
done

if [ "$mode" = calls ]; then
    $cc $flags -c "$here/calls.c" -o "$out/calls.o"
    objs="$objs $out/calls.o"
    $cc $flags -DCALLS_RUN "$here/calls.c" -o "$out/calls-run"
fi
$cc $flags -o "$out/zash" $objs src/zos_os31.o $libs
rm -f "$out"/*.o
echo ' LISTLOAD OUTPUT=MAP' | amblist "$out/zash" >"$out/zash.map"
chtag -tc IBM-1047 "$out/zash.map"
mkdir "$out/src"
cp -p src/*.[ch] "$out/src/"
{
    echo "$commit"
    $cc --version | sed -n 1p
    echo "$flags"
} >"$out/about"
mv "$out/stamp.new" "$out/stamp"
