#!/bin/sh
# Check the linkage rule of src/linkage.h, for `lua build.lua zos-lint`:
#
#   - a function that is external in the unity build is one that zashcheck or
#     zashfmt uses; any other has to be `static`, UNITY_STATIC or MVS_STATIC
#   - a function they use is not marked UNITY_STATIC or MVS_STATIC
#
# Linux only: the z/OS code is compiled against tests/tools/zos-shim.
set -eu
CC=${CC:-clang}
tmp=build/linkage
rm -rf "$tmp"
mkdir -p "$tmp"
trap 'rm -rf "$tmp"' EXIT

posix='-D_XOPEN_SOURCE=700'
zos='-D_XOPEN_SOURCE=700 -D_DEFAULT_SOURCE -Itests/tools/zos-shim
    -include tests/tools/zos-shim/zos_shim.h'
tools='tools/zashcheck.c tools/zashfmt.c tools/tool_stubs.c src/parser.c
    src/util.c src/alias.c src/input.c src/mvsfmt.c'

# The flags are lists of words.
# shellcheck disable=SC2086
{
    # As LLVM IR: mvsfmt.c has z/Architecture instructions.
    $CC -std=c23 -w $posix -S -emit-llvm -o "$tmp/unity-posix.ll" src/unity.c
    $CC -std=c23 -w $zos -S -emit-llvm -o "$tmp/unity-zos.ll" src/unity.c
    n=0
    for f in $tools src/sys_zos.c; do
        for os in posix zos; do
            flags=$zos
            [ $os = zos ] || flags=$posix
            case $os:$f in
            posix:src/sys_zos.c) continue ;;
            zos:src/mvsfmt.c) flags="$posix -DZASH_LINT_MVS" ;;
            esac
            for check in '' -DZASH_CHECK; do
                n=$((n + 1))
                $CC -std=c23 -w $flags $check -Isrc -c -o "$tmp/$n.o" "$f"
            done
        done
    done
}

grep -h '^define ' "$tmp"/unity-*.ll | grep -v '^define internal ' |
    sed 's/^[^@]*@\([A-Za-z_0-9]*\)(.*/\1/' | grep -v -x main |
    sort -u >"$tmp/external"
nm -u "$tmp"/*.o | awk 'NF == 2 { print $2 }' | sort -u >"$tmp/used"

bad=0
for f in $(comm -23 "$tmp/external" "$tmp/used"); do
    echo "check-linkage: $f: only the shell uses it: static or UNITY_STATIC" >&2
    bad=1
done
cat src/*.h | tr '\n' ' ' | tr ';' '\n' |
    sed -n 's/.*[YS]_STATIC .*[ *]\([a-z_0-9]*\)(.*/\1/p' | sort -u >"$tmp/marked"
for f in $(comm -12 "$tmp/marked" "$tmp/used"); do
    echo "check-linkage: $f: zashcheck or zashfmt uses it: not UNITY_STATIC" >&2
    bad=1
done
[ -s "$tmp/external" ] && [ -s "$tmp/marked" ] || bad=1
[ $bad = 0 ] && echo "check-linkage: $(wc -l <"$tmp/external") shared functions ok"
exit $bad
