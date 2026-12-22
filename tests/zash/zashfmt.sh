# zashfmt: deterministic shell script formatter tests.
F=${ZASHFMT:-$TESTS/../zashfmt}

# 1. Shebang, comments, nested if/elif/else/for/case/function, blank-line collapse
"$F" <<'IN'
#!/bin/sh   
# header comment   


if [ -n "$x" ]; then
echo "a"   
elif [ -n "$y" ]; then
    for i in 1 2 3; do
echo "$i"
    done
else
  # else comment
  case "$z" in
  foo|bar)
echo matched
    ;;
  *)
  echo other
  ;;
  esac
fi

foo() {
echo hi
}
IN
echo "=== rc1=$? ==="

# 2. -i 2 and -ci (indent case clauses)
"$F" -i 2 -ci <<'IN'
case "$x" in
a)
echo 1
;;
*)
echo 2
;;
esac
IN
echo "=== rc2=$? ==="

# 3. Here-document and multi-line string preserved verbatim
"$F" <<'IN'
if true; then
cat <<'EOF'
   untouched leading spaces
      and more   
EOF
msg="line1
   untouched line2"
fi
IN
echo "=== rc3=$? ==="

# 4. Syntax error rejected with exit code 2
"$F" <<'IN' 2>/dev/null
if true; then
echo missing fi
IN
echo "=== rc4=$? ==="

# 5. -d (check mode with exact line) and -w (in-place write) + idempotency
"$F" -d <<'IN'
if true; then
echo hi
fi
IN
echo "diff-stdin=$?"
tmp=$(mktemp "${TMPDIR:-/tmp}/zfmt-test.XXXXXX")
trap 'rm -f "$tmp"' EXIT
cat >"$tmp" <<'IN'
if true; then
echo hi
fi
IN
"$F" -d "$tmp" >/dev/null
echo "before-w=$?"
"$F" -w "$tmp"
echo "write=$?"
"$F" -d "$tmp" >/dev/null
echo "after-w=$?"
cat "$tmp"

# 6. Idempotency across real bench scripts
ok=1
for s in "$TESTS"/../bench/report.sh "$TESTS"/../bench/deploy.sh "$TESTS"/../bench/realistic/spool.sh; do
    p1=$("$F" "$s") || { ok=0; break; }
    p2=$(printf '%s\n' "$p1" | "$F") || { ok=0; break; }
    if [ "$p1" != "$p2" ]; then
        echo "not idempotent: $s"
        ok=0
    fi
done
echo "idempotent=$ok"

# 7. Trailing unescaped backslash at EOF without newline must not become \\\n
out=$(printf '2<\\' | "$F")
rc_bs=$?
printf '%s' "$out" | "$F" >/dev/null
rc_bs2=$?
echo "eof-backslash=$rc_bs,$rc_bs2"

# 8. The 16 MiB input limit: a file of exactly 16 MiB is read, one byte
#    more is refused with EFBIG.  Before read_fd_all() the buffer's growth
#    overshot the limit and refused the exact-size file too.
dd if=/dev/zero of=fmt16 bs=1048576 count=16 2>/dev/null
"$F" -l fmt16 >/dev/null 2>fmt16.err
case $(cat fmt16.err) in
*"too large"*) echo "limit-exact=refused" ;;
*) echo "limit-exact=read" ;;
esac
printf 'x' >> fmt16
"$F" -l fmt16 >/dev/null 2>fmt16.err
echo "limit-over=$?"
case $(cat fmt16.err) in
*"too large"*) echo "limit-over=refused" ;;
*) echo "limit-over=read: $(cat fmt16.err)" ;;
esac
rm -f fmt16 fmt16.err

# 9. Quoted strings and expansions that span lines (DESIGN.md, roadmap 4).
#    Each script is formatted, the output shown, formatted again to prove it
#    stable, and run before and after: the formatter must not change what a
#    script prints.
fmtcheck() {
    "$F" "$name.in" >"$name.out"
    echo "--- $name rc=$?"
    cat "$name.out"
    "$F" "$name.out" | cmp -s - "$name.out" || echo "$name: not stable"
    "$TSH" "$name.in" >"$name.want" 2>&1
    "$TSH" "$name.out" >"$name.got" 2>&1
    cmp -s "$name.want" "$name.got" || echo "$name: output changed"
}

# The string's lines are left alone, and the block stack picks up again
# after the `)`: inside if, and inside a subshell the `)` must not close.
name=cmdsub-quote
cat >"$name.in" <<'IN'
if true; then
x=$(printf '%s' '
    one
        two')
echo "$x"
fi
(
y=$(printf '%s' "
    three")
echo "$y"
)
echo out
IN
fmtcheck

# Outer double quotes, nested substitutions, $'...' with \' and `...`.
name=nested-quote
cat >"$name.in" <<'IN'
if true; then
a="$(printf '%s' '
    four')"
b=$(x=$(printf '%s' "
    five"); printf '%s' "$x")
c="$(printf '%s' "$(printf '%s' '
    six')")"
d=$(printf '%s' $'it\'s
    seven')
e=`printf '%s' '
    eight'`
printf '[%s]\n' "$a" "$b" "$c" "$d" "$e"
fi
IN
fmtcheck

# A body that spans lines is code: indented, with its own blocks, comments
# and here-documents, and its `)` goes back to the enclosing level.
name=cmdsub-body
cat >"$name.in" <<'IN'
if true; then
x=$( # a comment's quote opens nothing
if true; then
printf '%s' '
    nine'
fi
)
y="$(cat <<EOF
    ten
EOF
)"
echo "$x" "$y"
fi
IN
fmtcheck

# Inside $( ): a case pattern's `)`, `(( ))`, `$(( ))` and `<<<` neither close
# the substitution nor start a here-document.
name=cmdsub-parens
cat >"$name.in" <<'IN'
if true; then
f=$(case a in a) echo eleven;; esac)
(( g = 1 << 4 ))
h=$(echo $(( 2 << 1 )); (echo sub); cat <<<'here')
echo "$f" "$g" "$h"
fi
IN
fmtcheck

# Trailing blanks inside a string are part of it.
name=string-blanks
printf 'if true; then\necho "ten  \n    eleven"\nfi\n' >"$name.in"
fmtcheck
grep -c 'ten  $' "$name.out"

# A line after a backslash that ends a word continues that word: indenting
# it would split the word in two.
name=splice
printf 'if true; then\necho a\\\nb c \\\nd\nfi\n' >"$name.in"
fmtcheck

# Past LEX_MAX open contexts the formatter gives up on the rest of the file
# and copies it unchanged.
name=lex-max
i=0 open='' close=''
while [ $i -lt 70 ]; do
    open="$open\"\$(" close=")\"$close" i=$((i + 1))
done
{
    printf 'x=%secho %s\n' "$open" "'"
    printf "    kept'%s\n" "$close"
    printf 'if true; then\necho left\nfi\n'
} >"$name.in"
"$F" -s "$name.in" | cmp -s - "$name.in" && echo "lex-max=verbatim"
