# read: when what is left for the last variable is one field and the
# delimiter after it, the delimiter goes (FreeBSD builtins/read1).
for line in 'a,b,' 'a,b,c,' 'a,b,,' 'a,,' 'a, b ,' 'a,b ,c' ' 1 ,2 3,'; do
    printf '%s\n' "$line" | { IFS=', ' read x y; printf '[%s|%s] ' "$x" "$y"; }
    printf '%s\n' "$line" | { IFS=' ,' read x y z; printf '[%s|%s|%s]\n' "$x" "$y" "$z"; }
done
