echo 'single $x `y` \z'
echo "double \$x \`y\` \\z \"q\" \a"
echo a\ b 'c'"d"e\'f
x='a  b'
echo $x "$x" '$x'
echo "a
b"
echo a\
b
echo "$x"'$x'"$x"
echo '' "" | sed -n l
set -- '' ""; echo $#
echo "'" '"' "\\" '\\'
echo \$HOME \" \' \\
echo #comment
echo a#b 'c #d'
echo "tab	here"
