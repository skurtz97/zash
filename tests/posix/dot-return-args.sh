# POSIX dot (.) builtin: shared variable scope, return from dot script,
# inherited positional parameters, PATH lookup, and nested dot scripts.
mkdir sub
cat >sub/inner.sh <<'EOF'
INNER=yes
echo "inner:$1:$#"
return 7
echo "unreachable-inner"
EOF

cat >sub/outer.sh <<'EOF'
OUTER=1
echo "outer-before:$1:$2"
. ./sub/inner.sh
echo "outer-after:$?:$INNER"
OUTER=2
return 3
echo "unreachable-outer"
EOF

set -- alpha beta
. ./sub/outer.sh
echo "main:$?:$OUTER:$INNER"

# Dot searches PATH when the name has no slash.
cat >sub/onpath.sh <<'EOF'
FOUND_ON_PATH=ok
EOF
PATH=$PWD/sub:$PATH . onpath.sh
echo "path:$FOUND_ON_PATH"
