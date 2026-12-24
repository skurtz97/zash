# set -v echoes the lines read after it.
# From FreeBSD: bin/sh/tests/parser/set-v1.0 (see COPYRIGHT).
SH=$TSH

${SH} <<\EOF
echo one >&2
set -v
echo two >&2
echo three >&2
EOF
