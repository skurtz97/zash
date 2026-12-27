# Forkless (cd dir && cmd) and $(cd dir && cmd) via sys_spawn() cwd support,
# plus fallbacks when CWD affects expansion or redirections.
base=$PWD
mkdir sub
printf 'hello\n' > sub/f.txt

# 1. (cd dir && external) and $(cd dir && external): 0 forks.
(cd sub && /bin/sh -c 'printf "sub_and=%s\n" "${PWD##*/}"')
x=$(cd sub && /bin/pwd)
printf 'cmdsub=%s\n' "${x#"$base"/}"
[ "$PWD" = "$base" ] && echo "pwd_kept=yes"

# 2. Child sees updated PWD and OLDPWD.
(cd sub && BASE="$base" /bin/sh -c '[ "$OLDPWD" = "$BASE" ] && printf "env=%s|ok\n" "${PWD##*/}"')

# 3. Failing cd under && stops before right; under ; still runs right.
exec 3>&2 2>/dev/null
(cd no_such_dir && /bin/echo bad)
st1=$?
(cd no_such_dir; /bin/echo seq_ran)
st2=$?
exec 2>&3 3>&-
printf 'fail_and=%d fail_seq=%d\n' "$st1" "$st2"

# 4. Succeeding cd under ; and safe redirections (absolute / dup): 0 forks.
(cd sub; /bin/sh -c 'printf "sub_seq=%s\n" "${PWD##*/}"')
(cd sub && /bin/sh -c 'echo ok' >/dev/null 2>&1)
echo "safe_redir=$?"

# 5. Physical cd -P through a symlink: 0 forks.
ln -s sub link
z=$(cd -P link && /bin/pwd)
printf 'phys=%s\n' "${z#"$base"/}"

# 6. Fallbacks that must fork so CWD applies to redirs, globs, and cmdsub.
(cd sub && /bin/cat < f.txt)
(cd sub && /bin/echo *.txt)
y=$(cd sub && /bin/echo "$(pwd)")
printf 'cmdsub_arg=%s\n' "${y#"$base"/}"
