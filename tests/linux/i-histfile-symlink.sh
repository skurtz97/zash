# Interactive: HISTFILE names a file the shell rewrites, and the name comes
# from the environment.  A symlink is not followed, so a planted link cannot
# make the shell truncate another file; a huge file is read from its tail
# rather than whole.
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77

# Writing: the symlink's target must be untouched.
printf 'precious\n' >victim
ln -s victim histsave
PS1='$ ' ENV='' HISTFILE=histsave \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" <<'END'
send echo one\r
send exit\r
END
echo "victim: $(cat victim)"
test -L histsave && echo "histsave: still a link"

# Reading: a planted entry is not loaded.
printf 'echo planted\n' >planted
ln -s planted histread
PS1='$ ' ENV='' HISTFILE=histread \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" <<'END'
send \x1b[A
send echo after\r
expect after
send exit\r
END

# Size: a file larger than the read limit is read from its tail, so the
# newest entry is still the one recalled, with no partial line in front.
awk 'BEGIN { for (i = 0; i < 400000; i++) print "echo filler" i
             print "echo tail-mark" }' >big
PS1='$ ' ENV='' HISTFILE=big \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" <<'END'
send \x1b[A
expect echo tail-mark
send \x03
send exit\r
END
