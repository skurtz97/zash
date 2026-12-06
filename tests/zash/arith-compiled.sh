# Arithmetic is compiled the second time an expression comes, and run
# from the compiled steps after that (arith.c).  Each expression here is
# evaluated three times in a row, so the first run is interpreted and the
# other two compiled, and must agree: values, assignments (also to an
# integer variable), short-circuited and untaken branches that would
# assign or divide by zero, variables whose value is an expression,
# errors after side effects, and text the compiler leaves to the
# evaluator.  The expected output is the interpreter's.
cases='
x + y * 2
x += 1
x++ + ++y
x-- - --y, z++
(x, y, z = 9)
x ? y : z
z ? y++ : x++
x && y++
z && y++
z || x++
x || y++
z && 1/0
x || 1/0
x ? 1 : 1/0
z ? 1/0 : 2
1/z
x % z
x ? (y ? x : z) : (y = 100)
x > y ? x -= 1 : y -= 1
w = x ** 2 ** 2
-x ** 2
2 ** -1
-1 ** -3
n >> 1 << 3
~n ^ x | y & 7
!x == !z
x <= y || x >= y && x != y
r + 1
q * 2
s + 1
big + 1
-big - 2
h + o
16#ff + 2#101 + 36#z + 64#_
8#9
0x
1 +
(1
x = = 2
++x++
ti += 5
ti = x * 3
w = (x = 2) + (y = 3)
x, y, z
e + 1
     x    +    y   
x+=y-=z*=2
x <<= 2, x >>= 1, x |= 8, x &= 12, x ^= 3, x %= 5, x /= 2
x == 5 ? y : z ? 1 : 2
1 ? 2 : 3 ? 4 : 5
y-- && x--
(z && (y = 4)) || (x = 6)
z && (y = 4) || (x = 6)
x = 3, 1/0
x = 9, y +
z ? s : 1
z && s
0 && big2
x && z ? n : y
- - x
+ + x
- -x
--x
-- x
x--y
x - -y
x ? y : z = 7
'
printf '%s\n' "$cases" | while IFS= read -r e; do
    [ -n "$e" ] || continue
    printf '[%s]\n' "$e"
    "$TSH" -c '
        x=5 y=3 z=0 n=-7 s=abc r=x q=r big=9223372036854775807 h=0x1f o=017 e=
        typeset -i ti=4
        for k in 1 2 3; do
            v=$(( '"$e"' )) || { echo "  $k: error, status $?"; break; }
            echo "  $k: $v x=$x y=$y z=$z ti=$ti w=${w-unset}"
        done' 2>/dev/null
done
