touch a.c b.c c.h .hid 'sp ace' '[x]' abc
mkdir d d/e; touch d/f.c d/e/g.c
echo *.c
echo .*id
echo ?.?
echo [ab].c [!ab].? [a-b]*
echo d/*.c d/*/*.c */f.c
echo nomatch* "*.c" '*.c' \*.c
x='*.c'; echo $x "$x"
echo '[x]' \[x\]
echo a*c
echo */
set -f; echo *.c; set +f; echo *.c
case abc in a*) echo 1;; esac
case abc in a?c) echo 2;; esac
case abc in [!a]bc) echo no;; *) echo 3;; esac
case 'a*c' in 'a*c') echo 4;; esac
case abc in 'a*c') echo no;; "abc") echo 5;; esac
case a in b|a) echo 6;; esac
case x in (x) echo 7;; esac
p='a*'; case abc in $p) echo 8;; esac
case abc in "$p") echo no;; *) echo 9;; esac
case '' in '') echo 10;; esac
case a-b in a[-]b) echo 11;; esac
case ']' in []]) echo 12;; esac
case b in [a-c]) echo 13;; esac
case d in [a-c]) echo no;; *) echo 14;; esac
case 'a\b' in a\\b) echo 15;; esac
case /x/y in /*/y) echo 16;; esac
