# zashc: Lua-style binary IR compiler and transparent zash execution tests.
Z=${ZASH:-$TESTS/../zash}
ZC=${ZASHC:-$TESTS/../zashc}
[ -x "$Z" ] && [ -x "$ZC" ] || exit 77

work=$(mktemp -d "${TMPDIR:-/tmp}/zashc-test.XXXXXX")
trap 'rm -rf -- "${work:?}"' EXIT

cat > "$work/hello.sh" <<'IN'
greet() {
    name=$1
    printf 'hello %s (%d)\n' "$name" $((2 + 3))
}
for who in world zos; do
    greet "$who"
done
case "$1" in
ok) echo "arg=ok" ;;
*)  echo "arg=other" ;;
esac
IN

# 1. Parse-only (-p) succeeds without writing output
"$ZC" -p "$work/hello.sh"
echo "parse-only=$?"
[ ! -e "$work/hello.zashc" ] && echo "no-output=ok"

# 2. Compile to .zashc and run transparently with zash
"$ZC" -o "$work/hello.zashc" "$work/hello.sh"
echo "compile=$?"
"$Z" "$work/hello.zashc" ok
echo "run-rc=$?"

# 3. Disassemble (-l) an existing .zashc binary
"$ZC" -l "$work/hello.zashc" | head -n 5

# 4. Strip mode (-s) produces a runnable .zashc with line numbers zeroed
"$ZC" -s -o "$work/stripped.zashc" "$work/hello.sh"
"$ZC" -l "$work/stripped.zashc" | grep -q '\[L0\]' && echo "stripped=ok"
"$Z" "$work/stripped.zashc" nope | tail -n 1

# 5. Syntax error rejected with exit code 2
printf 'if true; then echo oops\n' | "$ZC" -p - 2>/dev/null
echo "bad-syntax=$?"

# 6. Corrupt .zashc file rejected cleanly by zash
printf '\033ZBC\001\000\000\000\000\000\000\001\000\000\000\000' > "$work/bad.zashc"
"$Z" "$work/bad.zashc" 2>/dev/null
echo "corrupt-rc=$?"
