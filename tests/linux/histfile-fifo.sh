# HISTFILE naming a FIFO is refused without blocking.  Opening a FIFO waits
# for the other end, and an interactive shell ignores SIGTERM, so a shell
# that opened it would hang at startup (reading) or at exit (writing) for
# good.  A hang shows as status 137 from the KILL.
command -v timeout >/dev/null 2>&1 || exit 77
mkfifo fifo || exit 77

# Reading at startup.
echo 'echo loaded' | HISTFILE=fifo ENV='' timeout --foreground -s KILL 5 "$TSH" -i 2>/dev/null
echo "load: $?"

# Writing at exit: HISTFILE is looked up again then.  Input from a pipe is
# not added to history, so it is loaded from a file to have something to save.
echo 'echo old' >hist
printf 'HISTFILE=fifo\necho saved\nexit\n' |
    HISTFILE=hist ENV='' timeout --foreground -s KILL 5 "$TSH" -i 2>/dev/null
echo "save: $?"
