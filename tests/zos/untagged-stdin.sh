# z/OS: EBCDIC text on an untagged standard input.
#
# zash converts what it reads from its own pipes (tagged IBM-1047) and
# from scripts (sys_input_cvt), but never switches conversion on for an
# inherited standard input: that setting lives on the open file
# description it shares with the commands it runs (DESIGN.md, "File
# tags").  zoslib-linked programs do switch it on, for an untagged stdin
# that is not a terminal, so zopen bash reads "hi" here and zash reads
# the EBCDIC bytes as they are.
#
# This pins the current behaviour.  Changing it is a design decision
# about shared descriptors, not a fix.  Verified on z/OS 3.1, with and
# without FILETAG(AUTOCVT,AUTOTAG) in _CEE_RUNOPTS.
[ -x /bin/echo ] || exit 77

# read prints "converted" if it got "hi", "raw" otherwise.
probe='read x; if [ "$x" = hi ]; then echo converted; else echo raw; fi'

# A pipe the shell made: tagged IBM-1047, so EBCDIC text is converted.
/bin/echo hi | "$TSH" -c "$probe"
# A pipe /bin/sh made: untagged, the bytes arrive as written.
/bin/sh -c "/bin/echo hi | \"$TSH\" -c '$probe'"
# An untagged file of EBCDIC text, as standard input.
# (A ">" in an ASCII zash tags the file it creates, so untag it after.)
/bin/echo hi >e1047
chtag -r e1047
"$TSH" -c "$probe" <e1047
# The same file tagged: conversion follows the tag.
chtag -tc IBM-1047 e1047
"$TSH" -c "$probe" <e1047
