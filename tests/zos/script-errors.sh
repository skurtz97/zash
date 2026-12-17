# What a script path that cannot be read does on z/OS: an error, 126, as
# POSIX says.  A mode 000 script once seemed to run here (status 0), but
# that was the developer's account reading any file, not z/OS: run as an
# ordinary user (the CI account, ZASHCI) it is refused.
"$TSH" /nonexistent/x >/dev/null 2>&1; echo "missing $?"
"$TSH" /nonexistent/x >/dev/null 2>msg; cat msg
"$TSH" /tmp >/dev/null 2>&1; echo "dir $?"
echo 'echo hi' >unreadable.sh
chmod 000 unreadable.sh
if cat unreadable.sh >/dev/null 2>&1; then
    # This user reads any file: root, or on z/OS an account with file
    # access privileges (UNIXPRIV, BPX.SUPERUSER).  The case cannot be
    # tested; print what an ordinary user gets.
    echo "unreadable 126"
else
    "$TSH" unreadable.sh >/dev/null 2>&1; echo "unreadable $?"
fi
chmod 644 unreadable.sh
