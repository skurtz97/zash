# shellcheck disable=SC2016
# 200000 nested parentheses must be reported, not overflow the stack.
# dash and bash both crash on this.  The expression goes into the shell's
# stdin, not into a file: on z/OS a redirect of another program's output gets
# tagged and converted, which garbles a generated ASCII script.  Only the head
# of the message is looked at, because some seds choke on a 400 KB line.
command -v python3 >/dev/null 2>&1 || exit 77
gen() { python3 -c 'print("echo $((" + "("*200000 + "1" + ")"*200000 + "))")'; }
gen | "$TSH" >/dev/null 2>&1
echo "status $?"
if gen | "$TSH" 2>&1 >/dev/null | head -c 200 | grep -q "expression nested too deeply"; then
    echo "message ok"
fi
"$TSH" -c 'echo $(((((1)))))'

# R-ARI-9: ** groups to the right, wraps like *, and a negative exponent
# gives the integer part of the real result.
echo $((2**10)) $((-2**2)) $((2**3**2)) $((2**0)) $(((-2)**3))
echo $((2**-1)) $(((-1)**-1)) $(((-1)**-2)) $((1**-5)) $((0**0))
echo $((2**63)) $((2**64)) $((3**40)) $((2**10%7)) $((1<<3**2))
echo $((x = 2 ** 5, x))
let "y = 3 ** 2" && echo "let $y"
((z = 2 ** 3)); echo "paren $z"
