# A bracket expression is one literal of a branch: a `|`, a `%` or a
# backslash inside it does not separate alternatives.  compile_branches()
# used to split `@([|a])` into the two branches `[` and `a]`, so the pattern
# matched `a]` and neither `|` nor `a`.
#
# Sections 1 to 5 are also what bash (with extglob on) and ksh print.
# Sections 6 and 7 are what bash prints, bar the one cell named there.

# 1. case: the characters of a bracket expression, one per match
for s in '|' a 'a]' b '' '|a'; do
    case $s in @([|a])) echo "one:$s:yes" ;; *) echo "one:$s:no" ;; esac
    case $s in @([a|b]|c)) echo "alt:$s:yes" ;; *) echo "alt:$s:no" ;; esac
done

# 2. case: the other characters a bracket expression can hold
for s in '%' 'x' '^' '!' '['; do
    case $s in @([%x])) echo "pct:$s:yes" ;; *) echo "pct:$s:no" ;; esac
    case $s in @([]x])) echo "first:$s:yes" ;; *) echo "first:$s:no" ;; esac
    case $s in @([!|a])) echo "not:$s:yes" ;; *) echo "not:$s:no" ;; esac
    case $s in @([[:alpha:]])) echo "class:$s:yes" ;; *) echo "class:$s:no" ;; esac
done

# 3. A backslash inside a bracket expression does not escape a `|`
for s in '|' a 'b'; do
    case $s in @([\|a])) echo "bslash:$s:yes" ;; *) echo "bslash:$s:no" ;; esac
done

# 4. Trimming: `#`, `##`, `%` and `%%` agree with the case above
x='a]'; echo "t1:${x#@([|a])}:${x##@([|a])}:${x%@([|a])}:${x%%@([|a])}"
y='|';  echo "t2:${y#@([|a])}:${y##@([|a])}:${y%@([|a])}:${y%%@([|a])}"
z='a';  echo "t3:${z#@([|a])}:${z##@([|a])}:${z%@([|a])}:${z%%@([|a])}"
w='ca|ab'
echo "t4:${w#@([|a]|c)}:${w##@([|a]|c)+([|a])}:${w%@([|a]|b)}:${w%%@([|a]|b)+([|a])}"

# 5. Replacement: the pattern is the same one the trim operators see
echo "r1:${x/@([|a])/_}:${x//@([|a])/_}"
echo "r2:${w/@([|a]|c)/_}:${w//@([|a]|c)/_}"
echo "r3:${w/#@([|a]|c)/_}:${w/%@([|a]|b)/_}"

# 6. A named class inside an extglob branch.  The bracket expression ends at
#    its own `]`, not at the one the class closes with: skip_bracket() used to
#    stop on `[:alpha:]`'s `]`, which cut `[[:alpha:]|x]` in two and made the
#    whole pattern match nothing.
#
#    Columns are A @([[:alpha:]|x])  B @([![:digit:]]|z)
#              C @([[:alpha:][:digit:]])  D @([[.a.]]|b)
#              E @([[=a=]]|b)  F @([[:alpha:]]|q)
#              G @([]x]|y)  H @([!]x])  I @([[:alpha]|x])
#
#    The one cell that differs from bash is row A, column E: zash's `[[=a=]]`
#    is an exact byte compare in match_bracket(), so it matches `a` and not
#    `A`, where bash's equivalence class matches both.  ksh differs from both
#    in column I, the malformed class with no `:]`.
t() { if [[ $1 == $2 ]]; then printf 'Y'; else printf '-'; fi; }
for s in a '|' x 1 ab q b ']' '[' '\' '' 'a]' 'a1' 'A'; do
    r=""
    r="${r}$(t "$s" '@([[:alpha:]|x])')"
    r="${r}$(t "$s" '@([![:digit:]]|z)')"
    r="${r}$(t "$s" '@([[:alpha:][:digit:]])')"
    r="${r}$(t "$s" '@([[.a.]]|b)')"
    r="${r}$(t "$s" '@([[=a=]]|b)')"
    r="${r}$(t "$s" '@([[:alpha:]]|q)')"
    r="${r}$(t "$s" '@([]x]|y)')"
    r="${r}$(t "$s" '@([!]x])')"
    r="${r}$(t "$s" '@([[:alpha]|x])')"
    echo "m:$s:$r"
done

# 7. Trimming and replacing with a named class in a branch
echo "n1:${z#@([[:alpha:]|x])}:${z%@([[:alpha:]|x])}"
echo "n2:${w#@([[:alpha:]]|q)+([[:alpha:]])}:${w//@([[:alpha:]]|q)/_}"
echo "n3:${w#@([]x]|y)}:${w%@([]x]|y)}"
