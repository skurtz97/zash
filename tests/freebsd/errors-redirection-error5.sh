# A failed redirection of a subshell is not fatal.
# From FreeBSD: bin/sh/tests/errors/redirection-error5.0 (see COPYRIGHT).

# A redirection error on a subshell should not abort the shell.
exec 2>/dev/null
( echo bad ) </var/empty/x
exit 0
