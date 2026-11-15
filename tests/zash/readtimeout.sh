# read -t.
echo line | { read -t 5 v; echo "ready: $? [$v]"; }
read -t 1 v </dev/null; echo "eof: $?"
{ sleep 2; echo late; } | { read -t 0.2 v; echo "timeout: $? [$v]"; }
read -t 2>/dev/null; echo "missing: $?"
read -t x v 2>/dev/null </dev/null; echo "bad: $?"
printf '%s\n' 'a\b' | { read -r -t 5 v; echo "$v"; }
echo 'a b c' | { read -rt5 x y; echo "$x|$y"; }
