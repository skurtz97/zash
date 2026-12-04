# z/OS: binary data through the shell's own pipes.
#
# An ASCII zash tags its pipes IBM-1047 text (set -o pipetag, the default
# in an ASCII build), where zoslib-linked programs tag theirs ISO8859-1.
# The 819 <-> 1047 conversion is one-to-one, so the bytes arrive intact
# when both ends convert or neither does.  The case that could break is
# a writer that turns conversion off for its own descriptor (gzip does)
# feeding a reader that leaves it on (coreutils base64 and cat do).
#
# Verified on z/OS 3.1: every line below is also what /bin/sh produces.
# zopen bash, whose pipes are tagged 819, gets `cat f.gz | base64` and
# `gzip -c | cat` wrong.
command -v gzip >/dev/null 2>&1 || exit 77
command -v base64 >/dev/null 2>&1 || exit 77

printf 'hello\nworld\n' >plain
gzip -c plain >ref.gz
base64 <ref.gz >want

# Writer off, ASCII reader on.
gzip -c plain | base64 >got
cmp -s want got && echo "gzip | base64: same"
# ASCII writer on, ASCII reader on.
cat ref.gz | base64 >got
cmp -s want got && echo "cat | base64: same"
# Writer off, ASCII reader on, into a file the shell tagged.
gzip -c plain | cat >got.gz
cmp -s ref.gz got.gz && echo "gzip | cat: same"
# Writer off, EBCDIC reader.
gzip -c plain | /bin/cat >got.gz
cmp -s ref.gz got.gz && echo "gzip | /bin/cat: same"
# Both ends binary-aware.
cat ref.gz | gzip -dc
