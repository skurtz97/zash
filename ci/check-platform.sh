#!/bin/sh
# Fail if a shell built for Linux holds z/OS code.
#
# usage: sh ci/check-platform.sh ./zash
#
# Shared sources keep what only z/OS has behind `if (SYS_MVS)` (src/sys.h),
# and the compiler leaves it out on Linux.  A call without the guard fails
# to link there; this finds the rest, such as a function that is not static
# and that nothing calls.
set -eu
zash=${1:?usage: check-platform.sh ZASH}
syms=$(nm "$zash" | awk '{print $NF}')
[ -n "$syms" ] || { echo "$zash: no symbols to check" >&2; exit 2; }
# mvs_outs_finish() does nothing there, and saves every caller a guard;
# ob_csi() writes a terminal's control sequence introducer.
found=$(echo "$syms" |
    grep -E '(^|_)(mvs|zos|dsn|csi|ccsid|ebcdic|e2a|a2e|tiot|pds|dynalloc|steplib|withdd|autocvt|jobname|zoau)(_|$)|_tag$|^tag_' |
    grep -vxE 'mvs_outs_finish|ob_csi|__abi_tag' || :)
if [ -n "$found" ]; then
    echo "$zash holds z/OS code:"
    echo "$found"
    exit 1
fi >&2
echo "check-platform: no z/OS code in $zash"
