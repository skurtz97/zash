# set -e: where it applies and where it does not.
set -e
false || true; echo "or-list ok"
if false; then :; fi; echo "if-cond ok"
while false; do :; done; echo "while-cond ok"
! true; echo "negated ok"
false && true; echo "and-list ok"
f() { false; echo "in function after false"; }
f || echo "function in || list: errexit off inside"
( false; echo not-reached ) || echo "subshell exited"
x=$(false; echo cmdsub-continues); echo "cmdsub: $x"
set +e; (set -e; false; echo not-here); echo "status=$?"
set -e
true | false | true; echo "pipe last true ok"
g() { return 3; }
g || echo "g failed: $?"
{ false; } || echo "group"
v=$(exit 5) || echo "assign status $?"
set +e
