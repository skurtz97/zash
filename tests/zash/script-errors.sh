# A script that cannot be read is an error, not an empty script.
"$TSH" /nonexistent/x >/dev/null 2>&1; echo "missing $?"
"$TSH" /nonexistent/x >/dev/null 2>msg; cat msg
"$TSH" /tmp >/dev/null 2>&1; echo "dir $?"
"$TSH" /tmp >/dev/null 2>msg; cat msg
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
