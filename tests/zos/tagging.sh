# z/OS: file tags and automatic conversion.
#
# What /bin/sh documents for _TAG_REDIR_IN, _TAG_REDIR_OUT and
# _TAG_REDIR_ERR (z/OS UNIX Command Reference, sh, "Shell variables for
# automatic conversion"), plus what zash adds: an ASCII build tags the
# files it creates through redirection and its pipes, and any build reads
# scripts in either character set.  See DESIGN.md, "File tags".
#
# The shell's own CCSID is printed as "self" so that one .exp serves both
# builds: ISO8859-1 for an ASCII build, IBM-1047 for an EBCDIC build.
#
# Verified on z/OS 3.1; the ls -T format is "t IBM-1047 T=on name".  The
# file a ">" creates is tagged with the character set of the program that
# first writes to it (DESIGN.md, "File tags and automatic conversion", has
# the table).
command -v chtag >/dev/null 2>&1 || exit 77
if [ "$(printf '\101')" = A ]; then self=ISO8859-1; else self=IBM-1047; fi

# Print a file's tag as: <t|b|m|-> <codeset or self or untagged> <T=..>
tag() {
    ls -T "$1" | awk -v self="$self" '{
        cs = $2 == self ? "self" : $2
        print $1, cs, $3
    }'
}

# The bytes of a file as they are, whatever its tag.
bytes() {
    _TAG_REDIR_IN=BIN od -An -tx1 <"$1" | tr -d ' \n' | tr '[:upper:]' '[:lower:]'
    echo
}

echo "-- default"
echo text >plain
tag plain
bytes plain
/bin/echo text >ibm
tag ibm
bytes ibm
# the second writer is converted to the first one's character set
{ echo a; /bin/echo b; } >mixed1
tag mixed1
bytes mixed1
{ /bin/echo b; echo a; } >mixed2
tag mixed2
bytes mixed2
# a zash started by zash leaves the tag to the first writer too
"$TSH" -c 'echo text' >nested
tag nested
# text added to untagged data, which is EBCDIC by convention
/bin/echo one >old; chtag -r old; echo two >>old
tag old
bytes old

echo "-- _TAG_REDIR_OUT"
_TAG_REDIR_OUT=TXT echo text >t1
tag t1
_TAG_REDIR_OUT=BIN echo text >b1
tag b1
# a one-command prefix does not persist
echo text >after
tag after
# an already tagged target keeps its tag
printf 'x\n' >keep; chtag -tc IBM-037 keep
_TAG_REDIR_OUT=TXT echo text >>keep
tag keep
# external writer: the tag is the writer's CCSID (cat is EBCDIC)
_TAG_REDIR_OUT=TXT cat plain >t2
ls -T t2 | awk '{ print $1, $2 }'
# lower case, as zopen's set-up exports it and /bin/sh accepts it
_TAG_REDIR_OUT=txt echo text >t3
tag t3
_TAG_REDIR_OUT=bin echo text >b3
tag b3

echo "-- _TAG_REDIR_ERR"
_TAG_REDIR_ERR=TXT ls /nonexistent 2>e1
ls -T e1 | awk '{ print $1, $3 }'

echo "-- exported reaches a child shell"
_TAG_REDIR_OUT=BIN; export _TAG_REDIR_OUT
"$TSH" -c 'echo text >c1'
tag c1
unset _TAG_REDIR_OUT

echo "-- _TAG_REDIR_IN"
# Bytes are written untranslated (binary tag), then tagged by chtag.
_TAG_REDIR_OUT=BIN printf 'hello\n' >in819     # ASCII bytes in an ASCII build
[ "$self" = IBM-1047 ] && _TAG_REDIR_OUT=BIN printf '\150\145\154\154\157\012' >in819
chtag -tc ISO8859-1 in819
_TAG_REDIR_IN=TXT cat <in819
_TAG_REDIR_IN=BIN od -An -tx1 <in819 | tr -d ' \n' | tr '[:upper:]' '[:lower:]'
echo

echo "-- pipeline stage tagged by _TAG_REDIR_OUT"
_TAG_REDIR_OUT=TXT; export _TAG_REDIR_OUT
echo through | cat
unset _TAG_REDIR_OUT

echo "-- here-document read by an EBCDIC tool"
cat <<END
here doc text
END

echo "-- scripts in the other character set"
# The bodies are written as octal bytes with a binary tag, so they are
# exactly IBM-1047 or ISO8859-1 whichever build writes them.
_TAG_REDIR_OUT=BIN printf '\205\203\210\226\100\206\231\226\224\140\361\360\364\367\025' >s1047
chtag -tc IBM-1047 s1047
_TAG_REDIR_OUT=BIN printf '\145\143\150\157\040\146\162\157\155\055\070\061\071\012' >s819
chtag -tc ISO8859-1 s819
_TAG_REDIR_OUT=BIN printf '\205\203\210\226\100\244\225\243\201\207\207\205\204\140\361\360\364\367\025' >u1047
chtag -r u1047
"$TSH" s1047
"$TSH" s819
. ./s819
"$TSH" u1047
# No newline in it: the characters alone say what it is.
_TAG_REDIR_OUT=BIN printf '\205\203\210\226\100\226\225\205\223\211\225\205' >o1047
chtag -r o1047
"$TSH" o1047
# IBM-037, where [ and ] are not where IBM-1047 has them.
_TAG_REDIR_OUT=BIN printf '\205\203\210\226\100\175\272\201\273\175\025' >s037
chtag -tc IBM-037 s037
"$TSH" s037
# UTF-8 is passed through, not cut down to ISO8859-1.
_TAG_REDIR_OUT=BIN printf 'x=h\303\251\necho $\173#x\175\n' >s1208
chtag -tc UTF-8 s1208
"$TSH" s1208

echo "-- binary output through a redirect"
# The tag and the conversion live on the descriptor, so a child inherits
# both.  A program that writes binary turns conversion off for its own
# output, and the archive must then be the one /bin/sh's redirect makes.
if command -v gzip >/dev/null 2>&1; then
    /bin/sh -c 'gzip -c plain >g1'
    "$TSH" -c 'gzip -c plain' >g2
    "$TSH" -c 'gzip -c plain >g3'
    # Compare the bytes, not the text the tags would make of them.
    _BPXK_AUTOCVT=OFF cmp -s g1 g2 && echo "stdout: same archive"
    _BPXK_AUTOCVT=OFF cmp -s g1 g3 && echo "redirect: same archive"
    gzip -dc g2 | head -n 1
fi
