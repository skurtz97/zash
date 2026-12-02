# shellcheck disable=SC2242  # exit 256/300 are the point of the test

# Exit statuses a user checks: explicit, wrapped, and from compound commands.
p() { printf '%s\n' "$*"; }

( exit 0 );   p "exit-0: $?"
( exit 1 );   p "exit-1: $?"
( exit 255 ); p "exit-255: $?"
( exit 256 ); p "exit-256: $?"
( exit 300 ); p "exit-300: $?"
( true;  exit ); p "bare-exit-true: $?"
( false; exit ); p "bare-exit-false: $?"
for _ in 1 2; do false; done; p "for: $?"
while false; do :; done;      p "while-never: $?"
until true; do :; done;       p "until-never: $?"
case x in y) : ;; esac;       p "case-nomatch: $?"
if false; then :; fi;         p "if-false: $?"
! true;                       p "not-true: $?"
! false;                      p "not-false: $?"
true && false;                p "and: $?"
false || true;                p "or: $?"
