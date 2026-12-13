# case.
for w in abc a.c 'a c' '' x '*' ABC 1; do
    case $w in
    a*c) r=a-c ;;
    "a c") r=quoted-space ;;
    '') r=empty ;;
    \*) r=star ;;
    [A-Z]*) r=upper ;;
    [0-9]) r=digit ;;
    *) r=other ;;
    esac
    echo "<$w> $r"
done
case x in (x) echo paren-pattern ;; esac
case x in x) ;; esac; echo "empty body status=$?"
case x in y) echo no ;; esac; echo "no match status=$?"
case abc in a|b|abc) echo alternation ;; esac
p='a*'; case abc in $p) echo var-pattern ;; esac
case abc in "$p") echo no ;; *) echo quoted-var-literal ;; esac
case 'a*' in "$p") echo literal-match ;; esac
case x in
x)
    echo multi
    echo line
    ;;
esac
case $(echo sub) in sub) echo cmdsub-subject ;; esac
case x in x) false ;; esac; echo "status from body=$?"
case "" in *) echo star-matches-empty ;; esac
case a in [!b]) echo negation ;; esac
case - in [a-]) echo dash-in-bracket ;; esac
case ] in []]) echo bracket-in-bracket ;; esac
case x in x) echo first ;; x) echo second ;; esac
# Quoted characters in a pattern are literal, including those that are
# only special inside brackets: "-" is not a range, "^" not a negation.
case m in [a"-"z]) echo quoted-dash-range ;; *) echo quoted-dash-literal ;; esac
case - in [a"-"z]) echo quoted-dash-matches-dash ;; esac
case b in ["^"a]) echo quoted-caret-negates ;; *) echo quoted-caret-literal ;; esac
case ] in [a"]"]) echo quoted-close-bracket ;; esac
