# The options z/OS asked for that every build has, and the time keyword.
# What jobnames and shareas do is in zos-spawn-options.sh.
echo "-- time keyword"
norm() { sed -e 's/[0-9][0-9]*/N/g'; }
{ time -p true; } 2>&1 | norm
{ time { sleep 0; :; }; } 2>&1 | norm
{ time -p; } 2>&1 | norm
f() { :; }
{ time f | cat; } 2>/dev/null; echo "status $?"
{ time false; } 2>/dev/null; echo "status $?"
{ ! time -p false; } 2>/dev/null; echo "negated $?"
# the report goes to the shell's stderr, not the timed command's
{ time -p echo out 2>/dev/null; } 2>&1 | norm
time=1; echo "time as a word: $time time"
g() { time -p :; }
sleep 0 &
{ g; } 2>&1 | norm

echo "-- accepted everywhere, so that a profile can be shared"
set -o | grep -E 'jobnames|shareas|msgid'

echo "-- set -o msgid"
set -o msgid
cd /nonexistent/dir 2>&1 | sed 's/^\(ZSH[0-9]*[EW]\) .*/\1/'
( . /nonexistent/file ) 2>&1 | sed 's/^\(ZSH[0-9]*[EW]\) .*/\1/'
set +o msgid
cd /nonexistent/dir 2>&1 | sed 's/^.*\(cd:\)/\1/'
