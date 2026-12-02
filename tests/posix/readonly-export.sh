# readonly and export: which operations fail and which reach the child.
p() { printf '%s\n' "$*"; }

readonly r=keep
if ( r=change ) 2>/dev/null; then p "assign-readonly: allowed"; else p "assign-readonly: refused"; fi
p "value: [$r]"
if ( unset r ) 2>/dev/null; then p "unset-readonly: allowed"; else p "unset-readonly: refused"; fi
export e=val
sh -c 'echo "child: [$e]"'
unset e; p "after-unset: [$e]"
( export e2=two; unset e2; p "unset-in-subshell: [$e2]" )
export -p >/dev/null;   p "export-p: $?"
readonly -p >/dev/null; p "readonly-p: $?"
