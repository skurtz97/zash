# -c without a command string is an error.
# From FreeBSD: bin/sh/tests/invocation/sh-c-missing1.0 (see COPYRIGHT).
SH=$TSH

! echo echo bad | ${SH} -c 2>/dev/null
