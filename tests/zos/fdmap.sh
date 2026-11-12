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
