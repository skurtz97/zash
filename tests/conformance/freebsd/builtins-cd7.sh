# cd to . and .. with CDPATH set.
# From FreeBSD: bin/sh/tests/builtins/cd7.0 (see COPYRIGHT).

set -e
cd /usr/bin
[ "$PWD" = /usr/bin ]
CDPATH=/:
cd .
[ "$PWD" = /usr/bin ]
cd ./
[ "$PWD" = /usr/bin ]
cd ..
[ "$PWD" = /usr ]
cd /usr/bin
cd ../
[ "$PWD" = /usr ]
