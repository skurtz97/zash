# Adversarial security and DoS regression tests.

# 1. printf huge field width / precision must fail cleanly, not OOM.
printf '%999999999s' x >/dev/null 2>&1; echo "printf-big-w=$?"
printf '%.999999999f' 0 >/dev/null 2>&1; echo "printf-big-p=$?"
printf '%*s' 999999999 x >/dev/null 2>&1; echo "printf-star-w=$?"
printf '%*s' -999999999 x >/dev/null 2>&1; echo "printf-star-neg=$?"
printf '%10s\n' ok

# 2. Extglob backtracking DoS guard: the extended-glob position-set matcher
#    must finish quickly.
s="aaaaaaaaaaaaaaaaaaaaaaaaaaaa"
case "$s" in +(+(a))b) echo "extglob=match" ;; *) echo "extglob=nomatch" ;; esac

# 3. Arithmetic recursion bomb must fail cleanly, not stack-overflow.
a=b b=a
("$TSH" -c 'a=b b=a; echo $((a))' >/dev/null 2>&1)
echo "arith-cycle=$([ $? -ne 0 ] && echo caught || echo escaped)"

# 4. Function recursion bomb must fail cleanly, not stack-overflow.
("$TSH" -c 'f() { f; }; f' >/dev/null 2>&1)
echo "func-recur=$([ $? -ne 0 ] && echo caught || echo escaped)"

# 5. Hostile TMPDIR (spaces, metacharacters) must not inject into heredoc.
hdir="$PWD/tmp dir \$(echo pwned)"
mkdir -p "$hdir"
res=$(TMPDIR="$hdir" "$TSH" -c 'cat <<EOF
hello heredoc
EOF')
echo "heredoc-tmpdir=$res"

# 6. set -C (noclobber) refuses to overwrite an existing regular file.
echo orig > ncfile
(set -C; echo bad > ncfile) 2>/dev/null
echo "noclobber-rc=$? content=$(cat ncfile)"

# 7. Forkless $(func) must isolate readonly, local, export, and hash.
ls >/dev/null
iso() {
    readonly RO_SUB=1
    export EXP_SUB=1
    hash -r
    echo inside
}
out=$(iso)
RO_SUB=2
echo "iso=$out ro=$RO_SUB exp=${EXP_SUB-unset} hash=$(hash | grep -c '/ls$')"
