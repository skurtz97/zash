# "function name { ...; }" is the Korn shell spelling of "name() { ...; }".
function f { echo "f got $1"; }
f one
function g() { echo g; }
g
function h
{
    echo "h $#"
    return 3
}
h a b; echo "status=$?"
function loop { for i in "$@"; do echo "<$i>"; done; }
loop x y
type f | head -1
unset -f f; f 2>/dev/null; echo "gone=$?"
$TSH -c 'function' 2>/dev/null; echo "syntax=$?"
$TSH -c 'function 1x { :; }' 2>/dev/null; echo "syntax=$?"
# $0 is the script, not the function name: ksh gives a "function" its own
# $0, zash does not (formal spec R-GRM-3).
echo "0=${0##*/}"
function f0 { echo "in-f0 ${0##*/}"; }
f0
g0() { echo "in-g0 ${0##*/}"; }
g0
