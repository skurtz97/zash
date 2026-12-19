# z/OS: binary data through the shell's own pipes.
#
# An ASCII zash tags its pipes IBM-1047 text (set -o pipetag, the default
# in an ASCII build), where zoslib-linked programs tag theirs ISO8859-1.
# The case to watch is a writer that turns conversion off for its own
# descriptor (gzip does) feeding a reader that leaves it on (coreutils
# base64 does).
#
# Verified on z/OS 3.1: every line below is also what /bin/sh produces.
# `cat` is whichever comes first in PATH, and it matters: IBM's
# `/bin/cat f.gz | base64` is intact here and wrong in zopen bash, whose
# pipes are tagged 819; coreutils' `cat f.gz | base64` is the reverse.
# See "File tags and automatic conversion" in DESIGN.md.
command -v gzip >/dev/null 2>&1 || exit 77
command -v base64 >/dev/null 2>&1 || exit 77

printf 'hello\nworld\n' >plain
gzip -c plain >ref.gz
base64 <ref.gz >want

# Writer off, ASCII reader on.
gzip -c plain | base64 >got
cmp -s want got && echo "gzip | base64: same"
# cat from PATH, ASCII reader on.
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
