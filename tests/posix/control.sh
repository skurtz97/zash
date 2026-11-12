if true; then echo 1; fi
if false; then echo no; else echo 2; fi
if false; then echo no; elif true; then echo 3; else echo no; fi
if false; then echo no; elif false; then echo no; fi; echo "status $?"
for i in a b c; do echo -n "$i "; done 2>/dev/null; echo
for i in; do echo no; done; echo "empty $?"
i=0; while [ $i -lt 3 ]; do i=$((i+1)); done; echo $i
i=0; until [ $i -ge 3 ]; do i=$((i+1)); done; echo $i
for i in 1 2 3 4; do [ $i = 2 ] && continue; [ $i = 4 ] && break; echo $i; done
for i in 1 2; do for j in a b; do [ $j = b ] && continue 2; echo $i$j; done; done
for i in 1 2; do for j in a b; do [ $j = b ] && break 2; echo $i$j; done; done
while true; do break; done; echo "break $?"
while false; do :; done; echo "nowhile $?"
true && echo and1; false && echo no; echo "s $?"
false || echo or1; true || echo no; echo "s $?"
true && false || echo chain
false || true && echo chain2
{ echo g1; echo g2; }
(echo s1; exit 3); echo "sub $?"
x=1; (x=2; echo $x); echo $x
case x in x) echo c1 ;; esac; case y in x) ;; esac; echo "case $?"
case a in a) echo first ;; a) echo no ;; esac
case a in *) false ;; esac; echo "casefalse $?"
for i in 1 2 3; do case $i in 2) continue ;; esac; echo $i; done
i=0; while :; do i=$((i+1)); case $i in 3) break ;; esac; done; echo $i
if true; then if false; then echo no; else echo nested; fi; fi
for i in "a b" c; do echo "[$i]"; done
for i in $(echo x y); do echo $i; done
while read a b; do echo "$b $a"; done <<E
1 2
3 4
E
true; while false; do :; done; echo $?
false; for i in; do :; done; echo $?
for i in 1 2 3; do false; done; echo $?
if false; then :; fi; echo $?
! { true; }; echo $?
{ false; } && echo no; echo $?
for i in 1; do break 5; done; echo "big break ok"
