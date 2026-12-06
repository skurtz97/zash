# A redirection word that fails to expand (`>${u?}`) raises an error after
# earlier redirections of the same command may have been opened, and
# inside $( ) after the pipe was made.  An interactive shell survives the
# error, so whatever was opened must be closed on the way out: each of
# these once left descriptors behind, until the shell ran out of them.
dir=${TMPDIR:-/tmp}/zash-rel.$$
mkdir "$dir" || exit 1
trap 'rm -rf "$dir"' EXIT
{
    for i in 1 2 3 4 5 6 7 8; do
        echo 'x=$(nosuch_rel 2>&1 >${u?unset})'
        echo 'x=$(ls 2>&1 >/dev/null >${u?unset})'
        echo "ls >$dir/f 2>$dir/g >\${u?unset}"
    done
    echo 'ls /proc/$$/fd >&3'
} | "$TSH" -i 3>"$dir/fds" >/dev/null 2>&1
# The shell's own: 0, 1, 2 and 3.
echo "descriptors open at the end: $(wc -l <"$dir/fds" | tr -d ' ')"
