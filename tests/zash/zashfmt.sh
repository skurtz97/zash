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
