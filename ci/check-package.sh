#!/bin/sh
# Check an installed zash package.
#
#   ci/check-package.sh NAME PROFILE
#
# NAME only labels the output. PROFILE is where the package puts the example
# .profile, which differs between RPM and Debian packages.
set -eux

[ "$(/usr/bin/zash -c 'echo "$1:$((16#FF))"' zash "$1")" = "$1:255" ]
for f in /etc/zashrc /etc/skel/.zashrc "$2"; do
    test -f "$f"
    /usr/bin/zash -n "$f"
done
/usr/bin/zashcheck -t lint /etc/zashrc /etc/skel/.zashrc "$2"
grep -qxF /usr/bin/zash /etc/shells
