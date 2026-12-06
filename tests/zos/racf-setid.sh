# z/OS: a set-user-ID shell does not run what the invoking user chose.
#
# Without -p (privileged) it takes the invoking user's ID at start-up, so
# the owner's is never used (main.c).  With -p it keeps it, until set +p.
#
# A copy of the shell owned by the test user, with the set-user-ID bit,
# is run by ZASHTST (tests/tools/zos-racf-setup.sh), so its real and
# effective user IDs differ.  Whatever ZASHTST puts in the environment
# must not run with the test user's ID: not the ENV file of an interactive
# shell, not $HOME/.profile of a login shell (POSIX and main.c), not a
# command substitution in PS4 under set -x, and not a function file found
# through FPATH (var.c).  The same copy without the bit runs all four,
# which shows that each probe works.  Skipped when
# `su -s ZASHTST` is not available or the file system ignores the bit.
# su starts in the current directory, which ZASHTST may not reach.
(cd / && su -s ZASHTST -c true) </dev/null >/dev/null 2>&1 || exit 77
dir=/tmp/zashsetid.$$
cleanup() {
    cd /
    rm -rf "$dir"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
mkdir "$dir" && chmod 777 "$dir" && cd "$dir" || exit 1
cp "$TSH" zash-plain && chmod 755 zash-plain
cp "$TSH" zash-setuid && chmod 4755 zash-setuid
echo ': >"$PWD/ran.env"' >envfile
echo ': >"$PWD/ran.profile"' >.profile
mkdir fpdir && echo 'zfpprobe() { : >"$PWD/ran.fpath"; }' >fpdir/zfpprobe
chmod 644 envfile .profile fpdir/zfpprobe

cat >try.sh <<'EOF2'
me=$(id -u)
ids=$(./zash-setuid -p -c 'id -u; id -u -r' | tr '\n' ' ')
case $ids in
"$me $me ") echo "set-user-ID bit ignored here"; exit 77 ;;
esac
who() {
    case $1 in
    "$me") echo "the invoking user" ;;
    "$OWNER") echo "the owner" ;;
    *) echo "unexpected uid $1" ;;
    esac
}
# Without -p the shell gives the owner's ID up at once, and so do the
# commands it runs; -p keeps it until `set +p`.
echo "set-user-ID copy runs as: $(who "$(./zash-setuid -c 'id -u')")"
echo "  its commands run as: $(who "$(./zash-setuid -c '/bin/sh -c "id -u"')")"
echo "with -p: $(who "$(./zash-setuid -p -c 'id -u')")"
echo "with -p, then set +p: $(who "$(./zash-setuid -p -c 'set +p; id -u')")"
echo "\$- with -p: $(./zash-setuid -p -c 'case $- in *p*) echo has p ;; *) echo no p ;; esac')"
for z in zash-plain zash-setuid "zash-setuid -p"; do
    rm -f ran.*
    echo : | ENV=$PWD/envfile ./$z -i >/dev/null 2>&1
    HOME=$PWD ./$z -l -c : >/dev/null 2>&1
    PS4='$(: >"$PWD/ran.ps4")+ ' ./$z -xc : 2>/dev/null
    FPATH=$PWD/fpdir ./$z -c zfpprobe >/dev/null 2>&1
    echo "$z ran:" $(ls ran.* 2>/dev/null) "(end)"
done
# The PS4 a set-ID shell uses instead is the default.
PS4='custom> ' ./zash-setuid -p -xc ': trace' 2>&1
EOF2
chmod 644 try.sh
OWNER=$(id -u)
export OWNER
su -s ZASHTST -c "cd \"$dir\" && \"$TSH\" try.sh"
