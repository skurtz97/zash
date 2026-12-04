# POSIX builtin and option edge cases: set -, pwd, command -pv, cd, umask.

# set - turns off -x and -v, and does not clear positional params when no args follow
set -- a b c
set -x -v
set -
case $- in
    *x*|*v*) echo "still-on" ;;
    *) echo "xv-off $#" ;;
esac
set - d e
echo "after-set-dash $# $1 $2"

# pwd -L, -P, combined -LP / -PL, --
mkdir -p realdir
ln -s realdir linkdir
(
    cd linkdir
    pL=$(pwd -L)
    pP=$(pwd -P)
    pLP=$(pwd -LP)
    pPL=$(pwd -PL)
    pDD=$(pwd --)
    [ "$pL" = "$pPL" ] && echo "pwd-L-ok"
    [ "$pP" = "$pLP" ] && echo "pwd-P-ok"
    [ "$pL" = "$pDD" ] && echo "pwd-dd-ok"
    [ "$pL" != "$pP" ] && echo "pwd-diff-ok"
)
pwd -z 2>/dev/null; echo "pwd-bad $?"

# command -p -v uses default PATH even when PATH is empty
(
    PATH=
    command -p -v sh >/dev/null && echo "cmd-pv-ok"
    command -pv sh >/dev/null && echo "cmd-pv-comb-ok"
)

# cd bad option
cd -z 2>/dev/null; echo "cd-bad-opt $?"

# umask multi-op and X
(
    umask 0111
    umask a+X
    umask
    umask 0022
    umask a+X
    umask
)
