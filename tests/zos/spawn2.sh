# z/OS: __spawn2() forkless (cd ... && cmd) and (umask ... && cmd), plus
# SPAWN_SETJOBNAME with shareas and _BPX_SHAREAS=MUST.
mkdir sub

# 1. Verify 0 forks for cd, umask, and cd+umask subshells / cmdsubs.
out=$(ZASH_PROCSTAT=1 "$TSH" -c '
    (cd sub && /bin/pwd >/dev/null)
    x=$(cd sub && /bin/pwd)
    (umask 077 && /bin/sh -c "umask")
    y=$(umask 027 && /bin/sh -c "umask")
    echo "cmdsub_umask=$y"
    (cd sub && umask 077 && /bin/sh -c "umask")
    printf "parent_umask=%s\n" "$(umask)"
' 2>&1)
printf '%s\n' "$out" | grep -v '^parent_umask='
# Verify parent umask was not changed to 0077.
case $(printf '%s\n' "$out" | grep '^parent_umask=') in
parent_umask=0077) echo "FAIL: parent umask leaked" ;;
parent_umask=*) echo "parent_umask_ok" ;;
esac

# 2. File-creating redir under (umask 077 && ...) falls back cleanly to fork.
(umask 077 && /bin/echo secret > sub/priv)
ls -l sub/priv | awk '{print $1}'

# 3. set -o jobnames uses SPAWN_SETJOBNAME: clean child env, works with
#    shareas and _BPX_SHAREAS=MUST, and honors explicit _BPX_JOBNAME.
set -o jobnames
env | grep -c '^_BPX_JOBNAME'
_BPX_SHAREAS=YES /bin/sh -c 'echo shareas_yes_ok'
_BPX_SHAREAS=MUST /bin/sh -c 'echo shareas_must_ok'
_BPX_JOBNAME=MINE env | grep '^_BPX_JOBNAME'
set +o jobnames
