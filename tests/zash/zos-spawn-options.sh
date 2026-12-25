# set -o jobnames and shareas: SPAWN_SETJOBNAME and _BPX_SHAREAS.
[ "$(command -v tag)" = tag ] || exit 77 # needs the z/OS code: ./build.sh mvs-paths-linux-asan
echo "-- set -o jobnames"
env | grep '^_BPX_' || echo none
set -o jobnames
# SPAWN_SETJOBNAME sets the job name via __spawn2() without polluting env.
env | grep -c '^_BPX_JOBNAME'
/usr/bin/env | grep -c '^_BPX_JOBNAME'
_BPX_JOBNAME=MINE env | grep '^_BPX_JOBNAME'
set +o jobnames
env | grep -c '^_BPX_JOBNAME'

echo "-- set -o shareas (foreground commands only)"
set -o shareas
env >out
grep '^_BPX_SHAREAS' out
env >all &
wait
grep -c '^_BPX_SHAREAS' all
x=$(env | grep -c '^_BPX_SHAREAS'); echo "cmdsub/pipe: $x"
_BPX_SHAREAS=NO env | grep '^_BPX_SHAREAS'
set +o shareas
