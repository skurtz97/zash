# ksh88 compliance extensions.

# 1. Tilde expansion ~+ and ~-
mkdir -p sub1 sub2
(
    cd sub1
    p1=$PWD
    cd ../sub2
    p2=$PWD
    [ "$(echo ~+)" = "$p2" ] && echo "tilde-plus-ok"
    [ "$(echo ~-)" = "$p1" ] && echo "tilde-minus-ok"
)

# 2. Dot builtin with positional arguments
printf 'echo "dot:$#:$1:$2"\n' >dotscript.sh
set -- outer1 outer2
. ./dotscript.sh inner1 inner2
echo "after-dot:$#:$1:$2"

# 3. cd old new
mkdir -p dir_alpha/leaf dir_beta/leaf
(
    cd dir_alpha/leaf
    cd alpha beta >/dev/null
    case $PWD in
        */dir_beta/leaf) echo "cd-sub-ok" ;;
        *) echo "cd-sub-fail:$PWD" ;;
    esac
    cd nope nope2 2>/dev/null; echo "cd-sub-bad:$?"
)

# 4. read var?prompt and read -s
printf 'hello world\n' | {
    read 'myvar?Enter: ' rest
    echo "read-prompt:$myvar:$rest"
}
printf 'histline\n' | {
    read -s hvar
    echo "read-s:$hvar"
}

# 5. typeset -Z, -LZ, -i base, +L/+R/+Z, auto-width, -t
typeset -Z5 znum=42
echo "Z5:[$znum]"
znum=abc
echo "Z5str:[$znum]"
typeset -LZ4 lz=007
echo "LZ4:[$lz]"
typeset -L autoL=abcd
autoL=xy
echo "autoL:[$autoL]"
typeset +L autoL
autoL=longer
echo "plusL:[$autoL]"
typeset -i16 hex=255
echo "hex:$hex"
typeset -i8 oct=64
echo "oct:$oct"
typeset -t tagged=yes
typeset -t | grep 'tagged=' >/dev/null && echo "tag-ok"

# 6. typeset -f / +f / -ft / -fu and FPATH autoloading
mkdir -p fpathdir
cat >fpathdir/greet <<'EOF'
function greet {
    echo "hello $1 from $0"
}
EOF
FPATH="$PWD/fpathdir"
typeset -fu greet
greet world
typeset +f greet
typeset -f greet | head -1

# 7. function f { } local $0, local options, local EXIT/ERR traps
set +f
function kshfn {
    set -f
    trap 'echo "fn-exit"' EXIT
    echo "kshfn-0:$0"
}
kshfn
case $- in
    *f*) echo "opt-leaked" ;;
    *) echo "opt-local-ok" ;;
esac

# 8. trap DEBUG
dcount=0
trap 'dcount=$((dcount + 1))' DEBUG
true
true
trap - DEBUG
[ "$dcount" -ge 2 ] && echo "debug-trap-ok"

# 9. $_ and ERRNO
echo first second >/dev/null
echo "underscore:$_"
case $ERRNO in
    [0-9]*) echo "errno-ok" ;;
esac

# 10. alias -t and alias -x
alias -x expal='echo exp'
alias -x | grep '^expal=' >/dev/null && echo "alias-x-ok"
alias -t sh
alias -t | grep '^sh=' >/dev/null && echo "alias-t-ok"

# 11. print -s (no-op in non-interactive, must succeed)
print -s "saved line"
echo "print-s:$?"

# 12. set -o markdirs, bgnice, gmacs, viraw
(
    set -o markdirs
    mkdir -p md_dir
    : >md_file
    echo md_*
)
for o in bgnice gmacs viraw markdirs; do
    set -o "$o" && set +o "$o" && echo "opt-$o-ok"
done
