# f() without a body is an error.
# From FreeBSD: bin/sh/tests/parser/empty-cmd1.0 (see COPYRIGHT).

! (eval ': || f()') 2>/dev/null
