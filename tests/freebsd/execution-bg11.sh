# A background job ignores SIGINT, and can trap SIGTERM.
# From FreeBSD: bin/sh/tests/execution/bg11.0 (see COPYRIGHT).
# Changed: the scratch directory is the runner's, not mktemp's.

T=$PWD/sh-test
mkdir $T
trap 'rm -rf $T' 0
cd $T || exit 3
mkfifo fifo1
# Use a trap, not the default action, since the shell may catch SIGINT and
# therefore its processing may be delayed.
{ trap 'exit 5' TERM; read dummy <fifo1; exit 4; } &
exec 3>fifo1
kill -INT "$!"
kill -TERM "$!"
exec 3>&-
wait "$!"
r=$?
[ "$r" = 5 ]
