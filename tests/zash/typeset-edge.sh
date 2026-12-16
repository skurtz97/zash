# typeset, whence, and print edge cases.

# typeset -ft / +ft: per-function xtrace without global set -x.
traced_fn() {
    echo "body:$1"
}
typeset -ft traced_fn
traced_fn one 2>&1 | sed 's/^+ /TRACE: /'
typeset +ft traced_fn
traced_fn two 2>&1 | sed 's/^+ /TRACE: /'

# typeset -ft on unknown function fails.
typeset -ft no_such_fn_xyz 2>/dev/null
echo "ft-missing=$?"

# typeset -i with separate base argument and bad bases.
typeset -i 16 hexv=255
echo "hex=$hexv"
typeset -i1 bad1=0 2>/dev/null
echo "bad-base1=$?"
typeset -i65 bad65=0 2>/dev/null
echo "bad-base65=$?"
typeset -i 99 bad99=0 2>/dev/null
echo "bad-base99=$?"
typeset -Q 2>/dev/null
echo "bad-opt=$?"
# -Z is ksh's zero fill, not a bad option.
typeset -Z3 zf=7
echo "zero-fill=$zf"
typeset -- dashvar=ok
echo "dashvar=$dashvar"

# whence -a with function + explicit executable path + missing -v.
my_wfn() { :; }
whence -a my_wfn
whence -va my_wfn
whence -v /bin/sh
whence -a /bin/sh
whence -v nonexistent_zash_cmd_xyz 2>/dev/null
echo "whence-missing=$?"

# print -s (history add) and -r / -n / --.
print -s "hist entry"
echo "print-s=$?"
print -rn -- "-n literal"
print ""
