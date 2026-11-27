# -t takes a bare number; anything else is a bad timeout rather than an
# accidental wait-for-ever, and a huge value is clamped, not overflowed.
"$TSH" -c 'read -t nan x </dev/null; echo "nan $?"'
"$TSH" -c 'read -t 1000000000000 x </dev/null; echo "huge $?"'
"$TSH" -c 'echo hi | { read -t 0.5 x; echo "read: $x"; }'
"$TSH" -c 'read -t -1 x </dev/null; echo "neg $?"'
