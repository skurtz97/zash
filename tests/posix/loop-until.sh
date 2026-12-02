# until, nested break/continue, and the status a loop leaves behind.
p() { printf '%s\n' "$*"; }

i=0
until [ "$i" -ge 3 ]; do i=$((i + 1)); p "until: $i"; done
for a in 1 2 3; do
    for b in x y; do
        [ "$b" = y ] && continue 2
        p "nest: $a$b"
    done
done
for i in 1 2 3 4; do [ "$i" -eq 3 ] && break; p "break: $i"; done
n=0
while [ "$n" -lt 5 ]; do
    n=$((n + 1))
    [ "$n" -eq 2 ] && continue
    p "continue: $n"
done
p "final-status: $?"
