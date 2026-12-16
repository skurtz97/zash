# zashcheck reports what in a script POSIX sh or the z/OS /bin/sh lacks,
# from zash's own parser.  zashcheck-input.txt has each construct it
# knows, then portable ones that must not be reported.
C=${ZASHCHECK:-$TESTS/../zashcheck}
[ -x "$C" ] || exit 77
cd "$TESTS/zash" || exit 1

"$C" zashcheck-input.txt
echo "status $?"
echo "posix only: $("$C" -t posix zashcheck-input.txt | wc -l | tr -d ' ')"
echo "ibm only: $("$C" -tibm zashcheck-input.txt | wc -l | tr -d ' ')"

printf 'echo ok\nx=$((1 + 2))\n' | "$C"
echo "portable: $?"

# A syntax error is reported, and so is what came before it.
printf 'let x=1\nif true; then\n' | "$C" 2>&1
echo "syntax error: $?"

"$C" no-such-file 2>/dev/null
echo "missing: $?"
"$C" -t bogus 2>/dev/null
echo "usage: $?"

# Here-strings, on a simple command and on a compound one.
printf 'cat <<< x\nwhile read l; do :; done <<< "$v"\n' | "$C"
echo "here-string: $?"
# bash and ksh93 parameter expansions that /bin/sh lacks.
printf 'echo ${v:1:2} "${v//a/b}" ${v/#a} ${!p}\n' | "$C"
echo "bash expansions: $?"
# printf -v, in both spellings; -v as an argument is not the option.
printf 'printf -v x %%s y\nprintf -vx y\nprintf %%s -v\n' | "$C"
echo "printf -v: $?"
