# RANDOM and SECONDS are computed when read.
case $RANDOM in *[!0-9]* | '') echo bad ;; *) echo number ;; esac
[ "$RANDOM" -ge 0 ] && [ "$RANDOM" -le 32767 ] && echo in-range
a=$RANDOM b=$RANDOM c=$RANDOM
[ "$a" = "$b" ] && [ "$b" = "$c" ] && echo "three equal draws"
RANDOM=7; a="$RANDOM $RANDOM"; RANDOM=7; b="$RANDOM $RANDOM"
[ "$a" = "$b" ] && echo reseeded
[ "$SECONDS" -lt 5 ] && echo small
SECONDS=1000; [ "$SECONDS" -ge 1000 ] && [ "$SECONDS" -lt 1005 ] && echo offset
# As far from the clock as a number gets: nothing overflows.
SECONDS=-9223372036854775808; [ "$SECONDS" -lt -9000000000000000000 ] && echo far
SECONDS=0
unset RANDOM; echo "[${RANDOM-unset}]"
RANDOM=5; echo "$RANDOM"
echo "$((RANDOM * 0))"
f() { local SECONDS=3; echo "$SECONDS"; }; f
