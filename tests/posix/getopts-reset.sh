# A new argument list drops a half-read option word (set -- and shift).
set -- -abc
getopts ab:c o; echo "$o"
set -- -ab
getopts ab: o; echo "$o"
getopts ab: o 2>/dev/null; echo "$o"
OPTIND=1
set -- -xy -z
getopts xyz o; echo "$o"
shift
OPTIND=1
getopts xyz o; echo "$o"
