seq() { awk "BEGIN { for (i = $1; i <= $2; i++) print i }"; }
printf 'line1\nline2\n\n' >f
x=$(<f); echo "[$x]"
echo $(<f)
echo "$(< f)"
x=$(<nonexistent) ; echo "s=$?"
echo big; seq 1 50000 >big; b=$(<big); echo ${#b}
