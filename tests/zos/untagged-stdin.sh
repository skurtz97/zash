# z/OS: EBCDIC text in a file or pipe that has no tag.
#
# zash converts what a "<" opens, when it is plainly IBM-1047 text
# (mvs_guess_charset).  It never switches conversion on for a standard
# input it inherited: that setting lives on the open file description,
# which belongs to whoever started the shell (DESIGN.md, "File tags").
# zoslib-linked programs do switch it on, so zopen bash reads "hi" from a
# pipe /bin/sh made and zash reads the EBCDIC bytes as they are.
#
# Verified on z/OS 3.1, with and without FILETAG(AUTOCVT,AUTOTAG) in
# _CEE_RUNOPTS.
[ -x /bin/echo ] || exit 77

# read prints "converted" if it got "hi", "raw" otherwise.
probe='read x; if [ "$x" = hi ]; then echo converted; else echo raw; fi'

echo "-- pipes"
# One the shell made: the tag follows the writer.
/bin/echo hi | "$TSH" -c "$probe"
# One /bin/sh made: untagged, the bytes arrive as written.
/bin/sh -c "/bin/echo hi | \"$TSH\" -c '$probe'"

echo "-- files"
# A ">" tags the file it creates, so untag it after.
/bin/echo hi >e1047
chtag -r e1047
# Opened by zash, for itself and for a child, on any descriptor.
read x <e1047; echo "$x"
"$TSH" -c "$probe" <e1047
x=; read x 3<e1047 <&3; echo "$x"
while read x; do echo "$x"; done <e1047
# _TAG_REDIR_IN=BIN asks for the bytes.
_TAG_REDIR_IN=BIN "$TSH" -c "$probe" <e1047
# Opened by /bin/sh: an inherited standard input is left alone.
/bin/sh -c "\"$TSH\" -c '$probe' <e1047"
# Tagged: conversion follows the tag.
chtag -tc IBM-1047 e1047
"$TSH" -c "$probe" <e1047

echo "-- not text"
# EBCDIC letters, but a NUL among them: binary, the bytes are kept.
_TAG_REDIR_OUT=BIN printf '\210\211\000\025' >bin
chtag -r bin
od -An -tx1 <bin | tr -d ' \n' | tr '[:upper:]' '[:lower:]'; echo
# Untagged ASCII is read as it is.
_TAG_REDIR_OUT=BIN printf 'hi\n' >a819
chtag -r a819
read x <a819; echo "$x"
