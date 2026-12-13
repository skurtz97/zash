# Security properties that hold on every platform.
#
# Each section is something the shell must never do.  Most are about
# data becoming code: a value that came from the environment, a file
# name, a variable or the shell's own listings must reach a command as
# the same bytes, and nothing in it may run.  A check that ran something
# leaves a file named pwned behind, so the check does not depend on
# where an error message or the injected command's output goes.
#
# This was tests/zash/security.sh until #129 replaced that file with
# resource-exhaustion checks.  The two sets are complementary, so this
# one came back under its own name (docs/security-tests.md).
#
# tests/zos/security.sh has the older checks (umask, the current
# directory and PATH, ENV, a file name as data) and runs on z/OS only;
# tests/zash/heredoc-private.sh checks the here-document temporary file.
# The expected output is reviewed by hand, not taken from dash: dash
# exits on the descriptor probe in section 6.
pwned() {
    if [ -e pwned ]; then
        echo "$1: RAN"
        rm -f pwned
    else
        echo "$1: inert"
    fi
}

echo "-- 1. functions are not imported from the environment"
# The forms bash has used for exported functions, and the Shellshock
# trailing command after one.
env 'f=() { : >pwned; }' 'BASH_FUNC_f%%=() { : >pwned; }' \
    "$TSH" -c 'f' 2>/dev/null
echo "call f: status $?"
pwned "function in the environment"
env 'x=() { :; }; : >pwned' "$TSH" -c : 2>/dev/null
pwned "command after a function definition"

echo "-- 2. a value is never run as code"
# Arithmetic in bash and ksh evaluates a variable's text as an expression
# and, for an array subscript, expands it: a[$(cmd)] runs cmd.  zash has
# no arrays, and every place that takes a number must reject the text.
for x in '$(: >pwned)' 'a[$(: >pwned)]' '`: >pwned`'; do
    echo "value $x"
    (z=$x; echo $((z))) >/dev/null 2>&1; pwned "  \$((name))"
    (echo $(($x))) >/dev/null 2>&1; pwned "  \$((\$x))"
    (let "y=$x") 2>/dev/null; pwned "  let"
    (typeset -i n; n=$x) 2>/dev/null; pwned "  typeset -i"
    ([[ $x -eq 1 ]]) 2>/dev/null; pwned "  [[ -eq ]]"
    ([[ $x == a ]]) 2>/dev/null; pwned "  [[ == ]]"
    (test "$x" -lt 2) 2>/dev/null; pwned "  test -lt"
    (set -- a b; shift "$x") 2>/dev/null; pwned "  shift"
    (exit "$x") 2>/dev/null; pwned "  exit"
    printf '%d\n' "$x" >/dev/null 2>&1; pwned "  printf %d"
    (ulimit -t "$x") 2>/dev/null; pwned "  ulimit"
    (read -t "$x" v </dev/null) 2>/dev/null; pwned "  read -t"
    (case a in $x) ;; esac); pwned "  case pattern"
    (: "${y:=$x}"; echo "$y") >/dev/null; pwned "  \${y:=value}"
    (cat <<EOF
$x
EOF
    ) >/dev/null; pwned "  here-document"
done
# The same text arriving in the environment.
env 'x=$(: >pwned)' "$TSH" -c 'echo $((x + 1))' >/dev/null 2>&1
pwned "environment value in arithmetic"

echo "-- 3. environment variables a script does not use are data"
# None of these may be expanded by a non-interactive shell that does not
# use them.  PS4 is left out: `set -x` expands it, command substitution
# included, as bash does.
for v in PS1 PS2 ENV CDPATH HISTFILE HISTSIZE MAIL MAILPATH MAILCHECK \
    OPTIND LINENO PPID TMOUT COLUMNS LINES FCEDIT HISTEDIT; do
    env "$v=\$(: >pwned)" "$TSH" -c 'cd / && true' 2>/dev/null
    pwned "$v"
done
# IFS is reset at start-up, so an inherited IFS cannot split words.
env IFS=/ "$TSH" -c 'x=a/b; set -- $x; echo "inherited IFS=/: $# field"'

echo "-- 4. printf has no %n"
# %n stores through a pointer in C.  Taken from data as a format, it would
# write to memory; the shell's printf refuses it.
printf 'a%nb\n' x 2>/dev/null
echo " literal %n: status $?"
fmt='%s%s%s%s%n%n'
printf "$fmt" 2>/dev/null
echo "format from data: status $?"

echo "-- 5. the shell's listings are re-input safely"
# set, export -p, alias and trap print what another shell reads back
# (alias prints the operands of an alias command).  A value holding
# quotes, a command substitution, backquotes, a newline and an escape
# sequence must come back as the same bytes, and only that.
esc=$(printf '\033')
v="it's \"\$(: >pwned)\" \`: >pwned\` ${esc}[1m
second line"
out=$(env -i "x=$v" "$TSH" -c 'export -p') &&
    "$TSH" -c "$out"'
[ "$x" = "$1" ] && echo "export -p: same value" || echo "export -p: CHANGED"' \
        sh "$v" 2>&1
pwned "export -p"
out=$(env -i "$TSH" -c 'x=$1; set' sh "$v") &&
    "$TSH" -c "$out"'
[ "$x" = "$1" ] && echo "set: same value" || echo "set: CHANGED"' \
        sh "$v" 2>&1
pwned "set"
a1=$("$TSH" -c 'alias "a=$1"; alias a' sh "$v")
a2=$("$TSH" -c "alias $a1"'
alias a')
[ "$a1" = "$a2" ] && echo "alias: same value" || echo "alias: CHANGED"
pwned "alias"
t1=$("$TSH" -c 'trap "$1" USR1; trap' sh "$v")
t2=$("$TSH" -c "$t1"'
trap')
[ "$t1" = "$t2" ] && echo "trap: same action" || echo "trap: CHANGED"
pwned "trap"

echo "-- 6. commands inherit no descriptor the shell keeps for itself"
# A child sees 0, 1 and 2 and whatever the script opened on purpose
# (exec 3> below), never the script being read, a here-document, a saved
# copy of a redirected descriptor or a pipe the shell made.  `true` and
# not `:` probes each one: a redirection error on a special builtin
# would end the probe shell.
probe='o=; n=3; while [ $n -lt 40 ]; do
    if { true <&$n; } 2>/dev/null; then o="$o $n"; fi; n=$((n + 1)); done
echo "open:${o:- none}"'
printf '"$TSH" -c '\''%s'\''\n' "$probe" >script.sh
printf 'script:        '; "$TSH" script.sh
printf 'here-document: '; "$TSH" -c "$probe" <<EOF
text
EOF
printf 'braces:        '; { "$TSH" -c "$probe" >&2; } >out 2>&1; cat out
printf 'while loop:    '
echo a >in
while read -r l; do "$TSH" -c "$probe"; done <in
printf 'pipeline:      '; echo | "$TSH" -c "$probe" | cat
printf 'substitution:  '; echo "$("$TSH" -c "$probe")"
printf 'function:      '; f() { "$TSH" -c "$probe"; }; f >out; cat out
printf 'exec 3>:       '; exec 3>f3; "$TSH" -c "$probe"; exec 3>&-

echo "-- 7. command search"
# A name without a slash is found on PATH only: not in the current
# directory when PATH is unset, not by `.`, and `command -p` uses the
# system's path whatever PATH says.
mkdir bin
printf '#!/bin/sh\n: >pwned\n' >bin/ls
printf '#!/bin/sh\n: >pwned\n' >bin/sh
chmod 755 bin/ls bin/sh
(cd bin && unset PATH && ls >/dev/null 2>&1)
pwned "unset PATH, ./ls"
(PATH=$PWD/bin command -p sh -c :)
pwned "command -p sh, PATH=./bin"
echo ': >pwned' >dotted
(PATH=/bin:/usr/bin; . dotted) 2>/dev/null
echo ". dotted: status $?"
pwned ". name from the current directory"
# A new PATH forgets where a name was found.
mkdir one two
printf '#!/bin/sh\necho one\n' >one/cmd
printf '#!/bin/sh\necho two\n' >two/cmd
chmod 755 one/cmd two/cmd
(PATH=$PWD/one:/bin:/usr/bin; cmd; PATH=$PWD/two:/bin:/usr/bin; cmd)

echo "-- 8. noclobber does not write through a dangling symlink"
# O_EXCL refuses a symlink, so `set -C` cannot be turned into creating
# a file somewhere else, the target an attacker's link points to.
ln -s "$PWD/target" link
(set -C; echo data >link) 2>/dev/null
echo "set -C >link: status $?"
[ -e target ] && echo "target: created" || echo "target: not created"

echo "-- 9. a file name is data"
: >'$(: >pwned)'
: >'`: >pwned`'
for f in *; do
    [ -f $f ] 2>/dev/null
    case $f in *pwned*) : ;; esac
done
pwned "names from a glob"
