# zshellcheck -t lint / -W: ShellCheck-style bug and z/OS pitfall checks.
C=${ZSHELLCHECK:-$TESTS/../zshellcheck}
[ -x "$C" ] || exit 77

# 1. Positive triggers for ZSC101..ZSC108
"$C" -t lint <<'IN'
[ -n $x ]
cd /tmp
export v=$(echo hi)
(alloc dd=MYDD dsn=SYS1.PARMLIB)
cat data.txt > data.txt
[ -n literal ]
echo $@
exit 0; echo dead
IN
echo "bad=$?"

# 2. Clean script must produce zero lint findings
"$C" -t lint <<'IN'
[ -n "$x" ]
cd /tmp || exit 1
if cd /tmp; then echo ok; fi
v=$(echo hi)
export v
alloc dd=MYDD dsn=SYS1.PARMLIB
cat data.txt > out.txt
echo "$@"
if true; then exit 0; fi
echo alive
IN
echo "clean=$?"

# 3. -W combines portability + lint checks
"$C" -W -t posix <<'IN'
local x=$(echo hi)
IN
echo "combined=$?"
