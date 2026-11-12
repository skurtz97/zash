echo a b; echo -n x; echo; echo
printf '%s|%5s|%-5s|%05d|%x|%o|%c|%%\n' str r l 42 255 8 char
printf '%d %d\n' 1 2 3 4
printf 'no newline'; printf '\n'
printf '%s\n'
printf '%b\n' 'a\tb\\c'
printf 'x\ty\\\n'
printf '%.3s|%10.2s|\n' abcdef xyz
printf '%d\n' 0x1f 010 -5
printf '%5d|%-5d|%+d\n' 3 3 3
cd /; pwd; cd - >/dev/null; cd /tmp && pwd; cd "$OLDPWD"
x=5; export x; sh -c 'echo $x'
y=6 sh -c 'echo $y'; echo "[$y]"
export z=7; sh -c 'echo $z'
readonly ro=1; (ro=2) 2>/dev/null; echo "ro $? $ro"
unset x; echo "[${x-unset}]"
set -- a b c d; shift; echo $*; shift 2; echo $*; (shift 5) 2>/dev/null; echo "shift $?"
eval 'echo eval $((1+1))'; eval "v=ev; echo \$v"
eval; echo "empty eval $?"
eval false; echo "eval false $?"
echo 'echo sourced $1; sv=1' >src.sh; . ./src.sh; echo $sv
: ignored args; echo "colon $?"
true; echo $?; false; echo $?
test 1 -eq 1 && echo t1; [ 1 -lt 2 ] && echo t2; [ a = a ] && echo t3; [ a != b ] && echo t4
[ -z "" ] && echo t5; [ -n x ] && echo t6; [ x ] && echo t7; [ "" ] || echo t8
[ -f src.sh ] && echo t9; [ -d . ] && echo t10; [ -e nope ] || echo t11; [ -s src.sh ] && echo t12
[ ! -f nope ] && echo t13; [ 1 -eq 1 -a 2 -eq 2 ] && echo t14; [ 1 -eq 2 -o 2 -eq 2 ] && echo t15
[ -r src.sh ] && [ -w src.sh ] && echo t16; [ -x src.sh ] || echo t17
[ "a b" = "a b" ] && echo t18; [ 5 -ge 5 ] && [ 5 -le 5 ] && [ 5 -ne 4 ] && echo t19
test; echo "empty test $?"; [ ]; echo "empty [ $?"
[ = = = ] && echo t20; [ ! ] && echo t21; [ ! "" ] && echo t22; [ -n ] && echo t23
[ \( a = a \) ] && echo t24; [ ! a = b ] && echo t25
umask 027; umask; umask 022
type echo >/dev/null && echo type-ok; type nonexistent_cmd >/dev/null 2>&1; echo "type $?"
command -v echo; command -v sh | grep -c /sh; command -v nonexistent_cmd; echo "cv $?"
command echo via-command
echo "a b c" | { read p q; echo "$q|$p"; }
echo "  lead  trail  " | { read l; echo "[$l]"; }
printf 'a\\b c\\\nd\n' | { read l; echo "[$l]"; }
printf 'a\\b\n' | { read -r l; echo "[$l]"; }
echo "1:2:3" | { IFS=: read a b c; echo "$c $b $a"; }
printf 'nonl' | { read l; echo "$? [$l]"; }
echo one | { read a b; echo "[$a] [$b]"; }
: | { read l; echo "eof $?"; }
wait; echo "wait $?"
set -- -a -b; echo "$1 $2"; set -- ; echo $#
getopts_test() { OPTIND=1; while getopts ab:c o; do echo "$o ${OPTARG-}"; done; shift $((OPTIND-1)); echo "rest: $*"; }
getopts_test -a -b arg -c file; getopts_test -ac -barg -- x y; getopts_test x
getopts_test -z 2>/dev/null
times >/dev/null; echo "times $?"
hash >/dev/null 2>&1; echo "hash $?"
exec echo exec-replaces
echo not-reached
