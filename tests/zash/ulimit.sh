# ulimit: only what is safe to check everywhere.
case $(ulimit) in unlimited | [0-9]*) echo "default is -f" ;; esac
case $(ulimit -n) in [0-9]*) echo "-n is a number" ;; esac
[ "$(ulimit -f)" = "$(ulimit)" ] && echo same
(ulimit -n 32; ulimit -n)
(ulimit -S -n 40; ulimit -S -n; ulimit -H -n | grep -c .)
(ulimit -f 100; ulimit -f)
ulimit -a | grep -c -- '-n)'
ulimit -Z 2>/dev/null; echo "status=$?"
ulimit -n abc 2>/dev/null; echo "status=$?"
(ulimit -c 0; ulimit -c)
