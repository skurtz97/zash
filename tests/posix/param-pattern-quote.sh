# Pattern removal with quoted and unquoted patterns: quoting makes it literal.
p() { printf '%s\n' "$*"; }

f=dir/file.tar.gz
p "ext: ${f%.gz}"
pat='*.tar'
p "unquoted: ${f%$pat}"
p "quoted-star: ${f%"*"}"
p "quoted-var: ${f%"$pat"}"
s='a*b'
p "escaped: ${s%\*}"
p "hash: ${f#"dir"}"
p "hash-plain: ${f#dir}"
