# z/OS: the shell as an unprivileged user that z/OS UNIX refuses things.
#
# Run as ZASHTST (tests/tools/zos-racf-setup.sh), against files the test
# user owns.  The test user may be a superuser through UNIXPRIV and never
# be refused, which would prove nothing.  Skipped when `su -s ZASHTST` is
# not available.
#
# What is checked: test -r/-w/-x say what the system will really allow (the
# shell asks access(), so ACLs and UNIXPRIV count), a refused redirection
# fails the command and changes nothing, `.` and a script without read
# permission fail, and `set -o jobnames` without READ to BPX.JOBNAME still
# runs the command, under the job name it had.
# su starts in the current directory, which ZASHTST may not reach.
(cd / && su -s ZASHTST -c true) </dev/null >/dev/null 2>&1 || exit 77
dir=/tmp/zashunix.$$
cleanup() {
    cd /
    rm -rf "$dir"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
mkdir "$dir" && chmod 755 "$dir" && cd "$dir" || exit 1

# The owner's files; ZASHTST is "other" to every one of them.
for m in 600 604 602 601 605; do
    printf 'echo ran f%s\n' $m >f$m
    chmod $m f$m
done
mkdir d700 d701 && chmod 700 d700 && chmod 701 d701
: >d701/inside

cat >try.sh <<'EOF'
# test against what an open or an exec really does.
for f in f600 f604 f602 f601 f605; do
    r=no w=no x=no R=no W=no X=no
    test -r $f && r=yes
    test -w $f && w=yes
    test -x $f && x=yes
    cat $f >/dev/null 2>&1 && R=yes
    (: >>$f) 2>/dev/null && W=yes
    ./$f >/dev/null 2>&1 && X=yes
    echo "$f: test -r $r -w $w -x $x | read $R write $W run $X"
done
# A refused redirection fails and leaves the file as it was.
echo changed >f604
echo "echo >f604: status $?, now: $(cat f604)"
echo added >>f602
echo "echo >>f602: status $?"
cat <f600
echo "cat <f600: status $?"
(. ./f600)
echo ". ./f600: status $?"
./f601
echo "./f601 (execute only): status $?"
(cd d700)
echo "cd d700: status $?"
(cd d701 && ls >/dev/null)
echo "cd d701 && ls: status $?"
test -r d701/inside && echo "test -r d701/inside: yes" || echo "test -r d701/inside: no"
# Job names: READ to BPX.JOBNAME is needed to choose one.
j=$(set -o jobnames; "$TSH" -c 'echo "$ZOS_JOBNAME"')
echo "jobnames: status $?"
case $j in
ZASH) echo "jobnames: renamed to ZASH" ;;
ZASHTST*) echo "jobnames: kept ZASHTSTn" ;;
*) echo "jobnames: unexpected $j" ;;
esac
EOF
chmod 644 try.sh
su -s ZASHTST -c "cd \"$dir\" && \"$TSH\" try.sh" 2>/dev/null
echo "f604 as the owner left it: $(cat f604)"
