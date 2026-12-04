# POSIX and ksh88 builtin polish: --, unset validation, cd -e, autoload, functions, whence -a.

# 1. -- on special builtins (shift, break, continue, return, dot, type, ulimit)
set -- one two three
shift -- 1
echo "shift:$#:$1"

for i in 1 2 3; do
    [ "$i" = 2 ] && break -- 1
    echo "brk:$i"
done

f() { return -- 7; }
f; echo "ret:$?"

printf 'echo "dotdd:$1"\n' >dotdd.sh
. -- ./dotdd.sh ok

type -- echo >/dev/null && echo "type-dd-ok"
ulimit -f -- >/dev/null && echo "ulimit-dd-ok"

# 2. unset rejects invalid variable names
unset 123 2>/dev/null; echo "unset-bad:$?"
unset a=b 2>/dev/null; echo "unset-eq:$?"

# 3. cd -P -e accepted
mkdir -p cde_dir
(cd -Pe cde_dir && echo "cd-Pe-ok")

# 4. autoload and functions builtins
mkdir -p fp2
cat >fp2/al_fn <<'EOF'
function al_fn {
    echo "autoloaded:$1"
}
EOF
FPATH="$PWD/fp2"
autoload al_fn
al_fn hi
functions +f al_fn
functions al_fn | head -1

# 5. whence -a finds builtin and external
mkdir -p wb1 wb2
printf '#!/bin/sh\necho 1\n' >wb1/mytool
printf '#!/bin/sh\necho 2\n' >wb2/mytool
chmod +x wb1/mytool wb2/mytool
(
    PATH="$PWD/wb1:$PWD/wb2:$PATH"
    n=$(whence -a mytool | wc -l | tr -d ' ')
    echo "whence-a:$n"
)
