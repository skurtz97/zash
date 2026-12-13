# Assorted expansions FreeBSD's suite caught.
set -- 1 2 3 4 5 6 7 8 9 10 11 12 13
# ${##x} and ${#%x} trim $# (expansion/trim7)
echo "${##} ${##1} ${###1} ${###} ${#%3} ${#%%} ${#}"
# a tilde in the word of a parameter expansion (expansion/tilde2)
HOME=/home/test
echo ${u-~} ${u-~/x} "${u-~}" ${HOME#~} ${u:=~/a:~/b}
case /home/test/y in ~/*) echo "case ~/*: match" ;; esac
# declaration utilities expand assignments as assignments (export2, readonly1)
w='@ @'
export v=$w e=~:~/bin
echo "[$v] [$e]"
readonly r=~:$w
echo "[$r]"
f() { local l=$w; echo "[$l]"; }
f
set -- "c=1 d=2"
export $1
echo "[$c] [$d]"
# quoted characters in a bracket expression are literal (case13, case22)
case ^ in [\^^]) echo "[\\^^]: match" ;; esac
case s in [\^^]) echo wrong ;; [s\]]) echo "[s\\]]: match" ;; esac
case 5 in [0"-9"]) echo wrong ;; *) echo '[0"-9"]: no range' ;; esac
case - in [0"-9"]) echo '[0"-9"]: dash' ;; esac
case b in [a\-c]) echo wrong ;; *) echo '[a\-c]: no range' ;; esac
# stderr of a function in $(...) follows 2>&1 (expansion/cmdsubst12)
g() { printf err >&2; echo out; }
x=$(g 2>&1)
echo "[$x]"
y=$(g 2>/dev/null)
echo "[$y]"
h() { echo x$(printf foo >&2)y; }
z=$(h 2>&1)
echo "[$z]"
