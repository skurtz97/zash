# zshellcheck -t lint / -W: ShellCheck-style bug and z/OS pitfall checks (ZSC101..ZSC150).
C=${ZSHELLCHECK:-$TESTS/../zshellcheck}
[ -x "$C" ] || exit 77

# 1. Positive triggers for ZSC101..ZSC150
"$C" -t lint <<'IN'
[ -n $x ]
cd /tmp
export v=$(echo hi)
(alloc dd=MYDD dsn=SYS1.PARMLIB)
cat data.txt > data.txt
[ -n literal ]
echo $@
exit 0; echo dead
echo $(date)
for f in $(ls *.c); do echo "$f"; done
cat file.txt | grep foo
read line
[ a = b ]
[ $? -ne 0 ]
echo $unquoted
trap "rm -f $tmp" EXIT
ls "~/docs"
x="$@"
echo "prefix $@"
printf "$msg\n"
[ -n "prefix$x" ]
[ "$a" = 1 -a "$b" = 2 ]
[ "$a" -eq foo ]
[[ $a =~ "foo.*" ]]
[[ $a == $b ]]
[ false ]
[ "$a" = "$a" ]
true && echo hi || echo bye
cmd 2>&1 > out.log
echo hi | read -r bar
ls | grep foo
grep foo file | wc -l
sudo echo hi > /etc/foo
while read -r host; do ssh "$host" uptime; done < hosts
rm -rf "$dir/"
rm -rf /
rm *
for f in $(find .); do echo "$f"; done
for l in $(cat file); do echo "$l"; done
echo -n hi
local outside=1
break
exit 300
for i in a b; do for i in c d; do echo "$i"; done; done
for x in "$var"; do echo "$x"; done
case "$x" in *) echo all;; foo) echo dead;; esac
find . -name *.c
ls | wc -l
cat //'SYS1.PARMLIB'
sed -i 's/a/b/' file
dcp "//'SYS1.PARMLIB'" OUT.DATA
dls USER.*
STEPLIB="//'CEE.SCEERUN'" cmd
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
echo "$(date)"
for f in *.c; do echo "$f"; done
grep foo < file.txt
read -r line
[ "$a" = b ]
[ $# -eq 0 ]
if some_cmd; then echo ok; fi
trap 'rm -f "$tmp"' EXIT
ls ~/docs
printf '%s\n' "$msg"
[ "$a" = 1 ] && [ "$b" = 2 ]
[ "$a" -eq 42 ]
[[ $a =~ foo.* ]]
[[ $a == "$b" ]]
cmd > out.log 2>&1
grep -c foo file
echo hi | sudo tee /etc/foo > /dev/null
while read -r host; do ssh -n "$host" uptime; done < hosts
rm -rf "${dir:?}/"
rm -- *
f() { local inside=1; echo "$inside"; }
for i in a b; do for j in c d; do echo "$i $j"; break; done; done
for x in "$@"; do echo "$x"; done
case "$x" in foo) echo foo;; *) echo rest;; esac
find . -name '*.c'
cat "//'SYS1.PARMLIB'"
sed 's/a/b/' file > file.tmp
dcp SYS1.PARMLIB OUT.DATA
dls 'USER.*'
STEPLIB=CEE.SCEERUN:CBC.SCCNCMP cmd
IN
echo "clean=$?"

# 3. -W combines portability + lint checks
"$C" -W -t posix <<'IN'
f() { local x=$(echo hi); }
IN
echo "combined=$?"
