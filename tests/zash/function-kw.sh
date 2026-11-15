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
