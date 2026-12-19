# z/OS: binary data, all 256 byte values (docs/tagging.md, rules B1 to B3).
. "$TESTS/tools/taglib.sh"
command -v gzip >/dev/null 2>&1 || exit 77
each_mode

all=
for a in 0 1 2 3; do
    for b in 0 1 2 3 4 5 6 7; do
        for c in 0 1 2 3 4 5 6 7; do all="$all\\$a$b$c"; done
    done
done
mk bin binary "$all"
want=$(raw bin)
is "the file itself" 512 ${#want}

# B1: into a file.
for p in "$gcat" /bin/cat; do
    rm -f o; $p bin >o; is "B1 $p bin >new" "$want" "$(raw o)"
    mk o binary ''; $p bin >o; is "B1 $p bin >binary" "$want" "$(raw o)"
    $p bin >>o; is "B1 $p bin >>binary" "$want$want" "$(raw o)"
    rm -f o; $p <bin >o; is "B1 $p <bin" "$want" "$(raw o)"
done

# B2: through a pipe, when both ends use one character set or the reader
# is one that turns conversion off for itself.
rm -f o; "$gcat" bin | "$gcat" >o; is "B2 zopen | zopen" "$want" "$(raw o)"
/bin/cat bin | /bin/cat >o2; is "B2 ibm | ibm" "$want" "$(raw o2)"
for p in "$gcat" /bin/cat; do
    for i in 1 2 3; do
        rm -f z o; $p bin | gzip -c >z; gzip -dc <z >o
        is "B2 $p | gzip" "$want" "$(raw o)"
        # ">" tagged it as text, and /bin/cat would convert it for that.
        chtag -b z
        rm -f o; $p z | gzip -dc >o
        is "B2 $p z | gzip -d" "$want" "$(raw o)"
    done
done
rm -f o; "$gcat" bin | "$gcat" | "$gcat" >o; is "B2 three stages" "$want" "$(raw o)"

# B3, a limit: a copy through a program of the other character set is
# converted as text.  _TAG_REDIR_OUT=BIN does not help dependably, here or
# under /bin/sh (4 of 12 right): the first of the two programs to get to the
# pipe settles its CCSID.  Two of z/OS's own are safe.
rm -f o; "$gcat" bin | /bin/cat >o
[ "$(raw o)" != "$want" ]; is "B3 zopen | ibm is converted" 0 $?
rm -f o; /bin/cat bin | "$gcat" >o
[ "$(raw o)" != "$want" ]; is "B3 ibm | zopen is converted" 0 $?
rm -f o o2
(
    export _TAG_REDIR_OUT=BIN
    /bin/cat bin | /bin/cat >o2
)
is "B3 BIN ibm | ibm" "$want" "$(raw o2)"
summary
