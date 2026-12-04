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
# ksh88: `function f0 { ...; }` sets $0 to the function name, while
# `g0() { ...; }` keeps the script's $0.
echo "0=${0##*/}"
function f0 { echo "in-f0 ${0##*/}"; }
f0
g0() { echo "in-g0 ${0##*/}"; }
g0
