# Interactive: a command's redirection error goes to its redirected
# standard error (tests/posix/redir-err-order.sh), and an expansion error
# in the middle of those redirections must not leave the shell's own
# diagnostics pointing there: the next error is seen on the terminal.
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
PS1='$ ' ENV='' HISTFILE='' \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" -i <<'END'
send unset u; cat 2>/dev/null >${u?unset}\r
expect $ 
send cat </nonexistent/in\r
expect $ 
send echo done\r
expect done
send exit\r
END
