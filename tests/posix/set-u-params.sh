# set -u: what a careful script relies on staying legal.
p() { printf '%s\n' "$*"; }
( set -u; p "at-empty: [$#]"; for a in "$@"; do p "no"; done ) ; p "at-empty-status: $?"
( set -u; p "dash: [${nosuch-}]" ); p "dash-status: $?"
( set -u; p "colon-dash: [${nosuch:-x}]" ); p "colon-status: $?"
( set -u; set -- a b; p "at: [$1][$2]" ); p "at-status: $?"
( set -u; p "star: [$*]" ); p "star-status: $?"
( set -u; f() { p "fn-pos: [${1-}] [$#]"; }; f ); p "fn-status: $?"
( set -u; p "len-unset: ${#nosuch}" ) 2>/dev/null; p "len-status: $?"
( set -u; nosuch=1; p "after-set: [$nosuch]" ); p "after-status: $?"
