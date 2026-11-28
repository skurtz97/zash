# Pathname expansion.
mkdir sub; touch a1 a2 b1 .hidden 'sp ace' sub/x sub/y '[x]' 'q?'
mkdir deep; mkdir deep/sub; ln -s a deep/link; ln -s nowhere deep/broken; touch deep/a
echo deep/* | tr ' ' '\n' | sort | tr '\n' ' '; echo
echo a*
echo *1
echo ?1 | tr ' ' '\n' | sort | tr '\n' ' '; echo
echo .* | tr ' ' '\n' | grep -v '^\.\.\?$'
echo *hidden*
echo nomatch*
echo [ab]2
echo [!a]1
echo sub/*
echo */x
echo 'a*' "a*" a\*
set -f; echo a*; set +f
echo "[x]" [[]x[]]
echo q\?
echo q?
x='a*'; echo $x "$x"
for f in sp*; do echo "<$f>"; done
echo [a-b]1
echo [[:digit:]]* | wc -w | tr -d ' '
echo [[:alpha:]]1
echo a[
echo sub/../a1
echo ./a1 .//a2
