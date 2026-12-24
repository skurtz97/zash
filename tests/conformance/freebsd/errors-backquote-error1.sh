# A syntax error inside `...` runs none of it.
# From FreeBSD: bin/sh/tests/errors/backquote-error1.0 (see COPYRIGHT).
SH=$TSH

echo 'echo `for` echo ".BAD"CODE.' | ${SH} +m -i 2>&1 | grep -q BADCODE && exit 1
exit 0
