# z/OS: spawn() fd_map edge cases - closed descriptors in the shell must
# become SPAWN_FDCLOSED, never an EBADF from spawn().
exec 3>&- 4>&- 5>&-
/bin/sh -c 'echo "fds closed ok"'
/bin/sh -c 'echo x >&3' 2>/dev/null || echo "3 stays closed"
exec <&-
/bin/sh -c 'echo "stdin closed in parent ok"'
/bin/sh -c 'echo to9 >&9' 9>&1
exec 2>&-
/bin/sh -c 'echo "stderr closed in parent ok"'
/bin/sh -c 'echo piped' | /bin/cat
x=$(/bin/sh -c 'echo captured'); echo "$x"
# The shell duplicates the terminal above its own descriptors, so a script
# that keeps many files open must still get a controlling terminal: the
# spawn map has to reach past them.
mkdir -p many
i=3
while [ $i -le 40 ]; do
    eval "exec $i>many/f$i"
    i=$((i + 1))
done
/bin/sh -c 'echo "many descriptors ok"'
i=3
while [ $i -le 40 ]; do
    eval "exec $i>&-"
    i=$((i + 1))
done
/bin/sh -c 'echo "and closed again"'
