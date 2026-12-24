# Disambiguation of '#' inside ${...} parameter expansions.
set --
echo "0:${#}:${##}"
set -- a b c
echo "3:${#}:${##}:${##1}:${###}:${####}"
set -- a b c d e f g h i j
echo "10:${#}:${##}:${##1}:${##10}:${###}"

var='#2345'
x='#'
y=''
echo "var:${var#}:${var##}:${var#\#}:${var#${x}}:${var#${y}}"

v='abc#def'
echo "len:${#v}:${v#a}:${v%f}:${v#*#}:${v%%#*}"
