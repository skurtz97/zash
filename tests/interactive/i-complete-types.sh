# Interactive: Tab completion entry-type handling (dirs, symlinks, execs).
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
mkdir -p realdir pbin/subdir
: > realfile
: > realdir/inside.txt
ln -s realdir symdir
ln -s realfile symfile
: > pbin/zznoexec
printf '#!/bin/sh\necho ran-real\n' > pbin/zzreal && chmod +x pbin/zzreal
ln -s zzreal pbin/zzlink

PS1='$ ' ENV='' HISTFILE='' PATH=$PWD/pbin:$PATH \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" >/dev/null <<'END'
# real directory and symlink-to-directory get "/"
send echo reald\tin\t\r
expect realdir/inside.txt
send echo symd\tin\t\r
expect symdir/inside.txt
# symlink-to-file gets space, not "/"
send echo symf\tok\r
expect symfile ok
# PATH command completion skips subdirs and non-execs, finds real and symlink execs
send zzr\t\r
expect ran-real
send zzl\t\r
expect ran-real
send exit\r
END
