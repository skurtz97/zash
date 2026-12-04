# An inherited PWD is kept only if it is an absolute path to the current
# directory with no . or .. component (POSIX); otherwise the shell sets it
# from the real directory.  pwd -L follows the same rule.
here=$(pwd -P)
mkdir sub
ln -s . link
check() {
    if [ "$2" = "$3" ]; then echo "$1: ok"; else echo "$1: got $2"; fi
}
check missing "$(PWD=/nonexistent "$TSH" -c 'echo "$PWD"')" "$here"
check other "$(PWD=$here/sub "$TSH" -c 'echo "$PWD"')" "$here"
check relative "$(PWD=sub/.. "$TSH" -c 'echo "$PWD"')" "$here"
check dotdot "$(PWD=$here/sub/.. "$TSH" -c 'echo "$PWD"')" "$here"
check dot "$(PWD=$here/. "$TSH" -c 'echo "$PWD"')" "$here"
check pwd-L "$(PWD=$here/sub/.. "$TSH" -c 'pwd')" "$here"
check symlink "$(PWD=$here/link "$TSH" -c 'echo "$PWD"')" "$here/link"
check cd-dotdot "$(cd sub && PWD=$here "$TSH" -c 'cd .. && echo "$PWD"')" \
    "$here"
check exported "$(unset PWD; "$TSH" -c 'env | grep "^PWD="')" "PWD=$here"
