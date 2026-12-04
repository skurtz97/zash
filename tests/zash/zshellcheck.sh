# zshellcheck reports what in a script POSIX sh or the z/OS /bin/sh lacks,
# from zash's own parser.  zshellcheck-input.txt has each construct it
# knows, then portable ones that must not be reported.
C=${ZSHELLCHECK:-$TESTS/../zshellcheck}
[ -x "$C" ] || exit 77
cd "$TESTS/zash" || exit 1

"$C" zshellcheck-input.txt
echo "status $?"
echo "posix only: $("$C" -t posix zshellcheck-input.txt | wc -l | tr -d ' ')"
echo "ibm only: $("$C" -tibm zshellcheck-input.txt | wc -l | tr -d ' ')"

printf 'echo ok\nx=$((1 + 2))\n' | "$C"
echo "portable: $?"

# A syntax error is reported, and so is what came before it.
printf 'let x=1\nif true; then\n' | "$C" 2>&1
echo "syntax error: $?"

"$C" no-such-file 2>/dev/null
echo "missing: $?"
"$C" -t bogus 2>/dev/null
echo "usage: $?"
