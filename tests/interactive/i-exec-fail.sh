# Interactive: a failed `exec` must not end the shell, must report its status,
# and must leave the shell's own descriptors alone after a redirection.
# A file that is found on PATH but may not be run is 126, not 127: the word
# "not found" is wrong for it.  shell_exec_try() used to report ENOENT for
# every failure to find a program, and so say 127 for a directory entry the
# shell is not allowed to execute.
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
PS1='$ ' ENV='' HISTFILE='' \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" -i <<'EOS'
send exec /nonexistent/cmd\r
expect $ 
send echo "rc=$?"\r
expect rc=127
send mkdir b\r
expect $ 
send echo x > b/nox\r
expect $ 
send chmod 644 b/nox\r
expect $ 
send PATH=$PWD/b:$PATH\r
expect $ 
send exec nox\r
expect $ 
send echo "rc=$?"\r
expect rc=126
send exec nothere\r
expect $ 
send echo "rc=$?"\r
expect rc=127
send exec nox > out2.txt\r
expect $ 
send echo after\r
expect after
send wc -c < out2.txt\r
expect 0
send exit\r
EOS