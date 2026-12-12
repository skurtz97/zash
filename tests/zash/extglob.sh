# ksh88 extended globbing: ?(...), *(...), +(...), @(...), !(...).

# 1. case statement matching
for s in "" a b ab ba aab c; do
    r=""
    case $s in @(a|b)) r="${r}@" ;; esac
    case $s in ?(a|b)) r="${r}?" ;; esac
    case $s in *(a|b)) r="${r}*" ;; esac
    case $s in +(a|b)) r="${r}+" ;; esac
    case $s in !(a|b)) r="${r}!" ;; esac
    echo "$s:$r"
done

# 2. [[ == ]] with nested extglobs and quoted literals
[[ aab == +(a)b ]] && echo "cond-plus-ok"
[[ xyz == !(foo|bar) ]] && echo "cond-bang-ok"
[[ foo == !(foo|bar) ]] && echo "cond-bang-bad" || echo "cond-bang-no"
[[ abbb == a@(x|+(b)) ]] && echo "cond-nest-ok"
[[ "@(a|b)" == "@(a|b)" ]] && echo "cond-quoted-ok"
[[ a == "@(a|b)" ]] && echo "cond-quoted-bad" || echo "cond-quoted-no"

# 3. Parameter trimming with extglob
x=00042
echo "trimL:${x##+(0)}"
y=file.tar.gz
echo "trimR:${y%.@(gz|bz2)}"

# 4. Pathname expansion with extglob
mkdir -p egdir
: >egdir/a.c
: >egdir/b.h
: >egdir/c.txt
: >egdir/d.o
echo "glob-at:" egdir/@(*.c|*.h)
echo "glob-bang:" egdir/!(*.o|*.txt)

# 5. An unbalanced `*(` is a `*` and a literal `(`, as in sh.  zash used
# to loop forever on it in a ${...#...} pattern.
h='feat(parser)'
echo "unbalanced:" "${h#*(}" "${h##*(}" "${h%%(*}" "${h#*(p}"
case $h in *\(*) echo "unbalanced-case: yes" ;; esac

# 6. A quoted "|" or ")" inside @( ) is literal, not an alternative.
x='a|b'
case $x in @(a"|"b)) echo "quoted-bar: literal" ;; esac
case a in @(a"|"b)) echo "quoted-bar: alternative" ;; *) echo "quoted-bar: a no" ;; esac
