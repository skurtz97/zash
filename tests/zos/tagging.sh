# z/OS: file tags and automatic conversion.
#
# zash does not tag or convert anything itself yet (see DESIGN.md,
# roadmap); these checks make sure that files and pipes keep working the
# way z/OS utilities expect when the shell is in the middle.
#
# VERIFY: not yet run.  The exact ls -T format is from the z/OS UNIX
# Command Reference.
command -v chtag >/dev/null 2>&1 || exit 77

printf 'hello\n' >f
chtag -tc ISO8859-1 f
ls -T f | awk '{ print $1, $2, $3 }'

# Redirection appends to a tagged file without changing the tag.
printf 'more\n' >>f
ls -T f | awk '{ print $2 }'

# A file the shell creates with > is untagged (no _TAG_REDIR_OUT support
# yet).
echo new >g
ls -T g | awk '{ print $1 }'

# With conversion on, a tagged text file reads correctly through cat in a
# pipeline and through the shell's own read.
_BPXK_AUTOCVT=ON; export _BPXK_AUTOCVT
cat f | wc -l | tr -d ' '
read -r first <f; echo "$first"

# chtag and ls report failures through the exit status.
chtag -tc ISO8859-1 nosuchfile 2>/dev/null
[ $? -ne 0 ] && echo "chtag failure seen"
