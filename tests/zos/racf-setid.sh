# z/OS: a set-user-ID shell does not run what the invoking user chose.
#
# A copy of the shell owned by the test user, with the set-user-ID bit,
# is run by ZASHTST (tests/tools/zos-racf-setup.sh), so its real and
# effective user IDs differ.  Whatever ZASHTST puts in the environment
# must not run with the test user's ID: not the ENV file of an interactive
# shell, not $HOME/.profile of a login shell (POSIX and main.c), and not a
# command substitution in PS4 under set -x (var.c).  The same copy without
# the bit runs all three, which shows that each probe works.  Skipped when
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
chmod 644 envfile .profile

cat >try.sh <<'EOF2'
ids=$(./zash-setuid -c 'id -u; id -u -r' | tr '\n' ' ')
case $ids in
"$(id -u) $(id -u) ") echo "set-user-ID bit ignored here"; exit 77 ;;
esac
for z in zash-plain zash-setuid; do
    rm -f ran.*
    echo : | ENV=$PWD/envfile ./$z -i >/dev/null 2>&1
    HOME=$PWD ./$z -l -c : >/dev/null 2>&1
    PS4='$(: >"$PWD/ran.ps4")+ ' ./$z -xc : 2>/dev/null
    echo "$z ran:" $(ls ran.* 2>/dev/null) "(end)"
done
# The PS4 a set-ID shell uses instead is the default.
PS4='custom> ' ./zash-setuid -xc ': trace' 2>&1
EOF2
chmod 644 try.sh
su -s ZASHTST -c "cd \"$dir\" && \"$TSH\" try.sh"
