# z/OS: binary data through the shell's own pipes.
#
# A pipe is ISO8859-1 text, or IBM-1047 when the program writing to it is
# one of z/OS's own (sys_pipe_writer), so the writer's bytes go in as they
# are.  IBM's cat and coreutils' cat are named in full, because which one
# comes first in PATH decides what a line tests.  The late writers matter:
# with a deferred tag, a reader already waiting set the tag instead.
#
# A copy through a program in the other character set (gzip -c x |
# /bin/cat) is converted as text.  See "File tags and automatic
# conversion" in DESIGN.md.
command -v gzip >/dev/null 2>&1 || exit 77
command -v base64 >/dev/null 2>&1 || exit 77
gcat=$(command -v gcat) || exit 77

# Compare the bytes, not the text the tags would make of them.
same() {
    if _BPXK_AUTOCVT=OFF cmp -s "$1" "$2"; then echo "$3: same"; else echo "$3: different"; fi
}

printf 'hello\nworld\n' >plain
gzip -c plain >ref.gz
# A ">" tags it as text, and /bin/cat would convert it on that account.
chtag -b ref.gz
base64 <ref.gz >want

gzip -c plain | base64 >got
same want got "gzip | base64"
"$gcat" ref.gz | base64 >got
same want got "gcat | base64"
/bin/cat ref.gz | base64 >got
same want got "/bin/cat | base64"
gzip -c plain | "$gcat" >got.gz
same ref.gz got.gz "gzip | gcat"
"$gcat" ref.gz | gzip -dc >got
same plain got "gcat | gzip -d"

x=$(/bin/cat ref.gz | { sleep 1; base64; })
[ "$x" = "$(cat want)" ] && echo "late reader: same"
for i in 1 2 3 4 5; do
    /bin/cat ref.gz | gzip -dc >got
    same plain got "/bin/cat | gzip -d"
done
