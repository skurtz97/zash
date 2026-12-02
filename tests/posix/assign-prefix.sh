# Variable assignments before a command: where they persist.
p() { printf '%s\n' "$*"; }

v=1; v=2 true;  p "external: [$v]"
v=1; v=2 :;     p "special-builtin: [$v]"
v=1; v=2 eval ':'; p "eval: [$v]"
v=1; v=2 printf ''; p "printf: [$v]"
f() { p "inside-fn: [$v]"; }
v=1; v=3 f;     p "after-fn: [$v]"
v=1; (v=4; p "subshell: [$v]"); p "after-subshell: [$v]"
v=1; v=5 sh -c 'echo "child: [$v]"'; p "after-child: [$v]"
