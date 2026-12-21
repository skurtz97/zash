# $LINENO after a $'...' that a \0 cuts short.
# From FreeBSD: bin/sh/tests/builtins/lineno3.0 (see COPYRIGHT).

echo before: $LINENO
dummy=$'a\0
'
echo after: $LINENO
