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

# 7. A crafted file must not reach the executor with fields the parser
#    could never produce: a redirection descriptor past 9 indexed
#    fdplan.map[10], and an assignment length past its word read beyond it.
printf '\033ZBC\001\000\000\000\001\000\000\000\016\000\000\000/dev/null\000cat\000\001\000\001\000\000\000\001\000\000\000\310\000\000\000\001\001\000\000\000\000\011\000\000\000\000\000\000\000\001\000\000\000\000\000\000\000\000\000\011\000\000\000\000\000\000\000\001\000\000\000\001\012\000\000\000\003\000\000\000\000\000\000\000\001\000\000\000\000\000\012\000\000\000\003\000\000\000' > "$work/fd.zashc"
"$Z" "$work/fd.zashc" </dev/null 2>/dev/null
echo "bad-fd-rc=$?"
printf '\033ZBC\001\000\000\000\001\000\000\000\004\000\000\000A=1\000\001\000\001\000\000\000\000\000\000\000\001\000\000\000\001\000\000\000\000\003\000\000\000\000\000\377\177\001\000\000\000\000\000\000\000\000\000\003\000\000\000\000\000\000\000' > "$work/assign.zashc"
"$Z" "$work/assign.zashc" 2>/dev/null
echo "bad-assign-rc=$?"

# 8. A function defined inside a command substitution still runs, and its
#    arena is released with the rest of the program.
cat > "$work/nested.sh" <<'IN'
x=$(inner() { echo nested; }; inner)
echo "x=$x"
IN
"$ZC" -o "$work/nested.zashc" "$work/nested.sh" && "$Z" "$work/nested.zashc"
