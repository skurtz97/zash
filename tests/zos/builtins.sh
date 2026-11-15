# z/OS: the tag, alloc and free builtins.
# VERIFY: not yet run.  Expected output written from the design.
printf 'x\n' >f
tag -t -c IBM-1047 f && tag f | awk '{ print $1, $2, $3, $4 }'
tag -m -c ISO8859-1 f && tag -p f | awk '{ print $1, $2, $3 }'
tag -b f && tag f | awk '{ print $1, $2, $3 }'
tag -r f && tag f | awk '{ print $1, $2, $3 }'
tag -t -c NO-SUCH-CODESET f 2>/dev/null; echo "unknown code set: $?"
tag nosuchfile 2>/dev/null; echo "missing file: $?"
# agrees with chtag
tag -t -c ISO8859-1 f
chtag -p f | awk '{ print $1, $2 }'
# alloc and free (the DD lives in the shell's address space)
alloc 'dd(zashin)' "da('sys1.maclib(getmain)')" shr 'msg(2)'; echo "alloc: $?"
free 'dd(zashin)'; echo "free: $?"
free 'dd(zashin)' 2>/dev/null; echo "free again: $?"
