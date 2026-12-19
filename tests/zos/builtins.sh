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
# BPXWDYN is a system load module; without it alloc and free have no way
# to build the SVC 99 request.  That is the system's business, not the
# shell's, so the rest is skipped rather than recorded as a failure.
alloc 'dd(zashcheck)' "da('sys1.maclib(getmain)')" shr 'msg(2)' 2>&1 |
    grep -q 'cannot load BPXWDYN' && exit 77
free 'dd(zashcheck)' >/dev/null 2>&1
# alloc and free (the DD lives in the shell's address space)
alloc 'dd(zashin)' "da('sys1.maclib(getmain)')" shr 'msg(2)'; echo "alloc: $?"
free 'dd(zashin)'; echo "free: $?"
free 'dd(zashin)' 2>/dev/null; echo "free again: $?"
# free with bare DD names: one request each
alloc -v d1 "da('sys1.maclib(getmain)')" shr 'msg(2)'
alloc -v d2 "da('sys1.maclib(getmain)')" shr 'msg(2)'
free "$d1" "$d2"; echo "free names: $?"
alloc -q "$d1" || alloc -q "$d2" || echo "both are gone"
free "$d1" 2>/dev/null; echo "free a name again: $?"
# One that fails does not stop the others.
alloc -v d1 "da('sys1.maclib(getmain)')" shr 'msg(2)'
free zashnone "$d1" 2>/dev/null; echo "free, one unknown: $?"
alloc -q "$d1" || echo "the other is gone"
free 2>&1 | sed 's/^.*line [0-9]*: //'
free 2>/dev/null; echo "free none: $?"
free zashin 2>&1 | sed 's/^.*line [0-9]*: //' | cut -c1-5
# It was called unalloc until 2026-12-19.
command -v unalloc || echo "no unalloc"
