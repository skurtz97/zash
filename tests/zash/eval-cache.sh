# eval keeps the parse of a string that is one command and runs it again
# without parsing (exec.c, "eval's parse cache").  Everything here must
# behave as if each string were parsed afresh.

# The values are read when the command runs, not when it was parsed.
for i in 1 2 3; do eval "x_$i=\$((i * 10))"; done
for i in 1 2 3; do eval 'echo "x_$i=$(( x_'"$i"' ))"'; done

# Parsing reads the aliases, so a changed alias is a different parse.
# The loop runs the string from one line, the same key each time.
greet() { echo "function $*"; }
s='greet world'
for a in 'echo hello' 'echo hello' 'echo bye' -; do if [ "$a" = - ]; then unalias greet; else alias greet="$a"; fi; eval "$s"; done
unset -f greet

# A tree counts its lines from where the string was read.
s='echo "line $LINENO"'
eval "$s"
eval "$s"
lf() { eval "$s"; }
lf
lf
for i in 1 2; do eval "$s"; done

# Only a string that is one command is kept; the rest still run whole.
eval 'a=1
b=2; echo "a=$a b=$b"'
eval 'echo one; echo two
'
for i in 1 2; do eval 'm=$i
echo "multi $m"'; done
eval '   '
echo "blank: $?"

# A function a string defines outlives the string's entry.
for i in 1 2; do eval 'ef() { echo "ef $i"; }'; ef; done
eval 'kept() { echo "kept alive"; }'
i=0
while [ $i -lt 1500 ]; do eval "fill_$i=$i"; i=$((i + 1)); done
kept

# A string run from the cache that turns the cache over, its own entry
# included: the first run caches it, the second evals 5000 new strings.
s='if [ "$churn" ]; then j=0; while [ $j -lt 5000 ]; do eval "churn_$j=$j"; j=$((j + 1)); done; fi; echo "churn ${churn:-no} ${churn_4999-}"'
for churn in '' yes; do eval "$s"; done

# The same string inside itself.
s='if [ $d -lt 3 ]; then d=$((d + 1)); eval "$s"; fi'
d=0
eval "$s"
echo "depth $d"

# Errors, statuses and break, continue and return.
s='echo "${nosuch?is unset}"'
(eval "$s") 2>/dev/null
echo "error: $?"
(eval "$s") 2>/dev/null
echo "error again: $?"
eval false
echo "false: $?"
for i in 1 2 3 4; do eval 'if [ $i = 2 ]; then continue; fi; if [ $i = 4 ]; then break; fi'; echo "loop $i"; done
rf() { eval 'return 7'; echo not-reached; }
rf
echo "return: $?"
rf
echo "return again: $?"

# A here-document is part of the command it follows.
s='IFS= read -r line <<EOF
v=$v
EOF
'
for v in a b; do eval "$s"; echo "$line"; done

# Trap actions go through the same path.
c=0
trap 'c=$((c + 1))' DEBUG
: 1
: 2
: 3
trap - DEBUG
echo "debug traps: $c"
