# The verdict in tests/linux/unlink-fail.sh has to reject a missing diagnostic,
# an extra line, and a status that differs between runs even when no diagnostic
# was printed.  Each mutation has to make that test fail AND show the
# mutation's own verdict, so a harness error or a broken baseline cannot count
# as a rejection.
d=$(command -v fdstat) || exit 77
d=${d%/*}
[ -f "$d/unlinkfail.so" ] || { echo "no $d/unlinkfail.so"; exit 1; }
bad=0

# 1. The unmutated test has to pass before anything below means anything.
if PATH=$d:$PATH sh "$TESTS/run.sh" "$TSH" linux/unlink-fail >mut.out 2>&1; then
    echo "control: ok"
else
    echo "control: FAILED"
    bad=1
fi

# 2. Preload mutations: nonzero status and the expected verdict in mut.out.
check() { # $1 mutation, $2 expected verdict text
    if PATH=$d:$PATH UNLINKFAIL_MUTATE=$1 \
        sh "$TESTS/run.sh" "$TSH" linux/unlink-fail >mut.out 2>&1; then
        echo "$1: accepted"
        bad=1
    elif grep -q -- "$2" mut.out; then
        echo "$1: rejected $2"
    else
        echo "$1: rejected without $2"
        bad=1
    fi
}
check drop missing-diagnostic
check blank line-count

# 3. A status-only mutation: no diagnostic at all, but one of the four runs
#    returns 7 while the others return 0.  Driven through the extracted inner
#    script with a stub cat.
mkdir -p muts/bin muts/tmp
in_inner=0
while IFS= read -r line; do
    case $line in
    "cat > inner.sh <<'INNER'") in_inner=1 ;;
    INNER) in_inner=0 ;;
    *)
        if [ "$in_inner" = 1 ]; then
            printf '%s\n' "$line"
        fi
        ;;
    esac
done < "$TESTS/linux/unlink-fail.sh" > muts/inner.sh
cat > muts/bin/cat <<'STUB'
#!/bin/sh
n=0
if [ -f "$MUT_COUNT" ]; then
    read n < "$MUT_COUNT"
fi
n=$((n + 1))
echo "$n" > "$MUT_COUNT"
if [ "$n" -eq 2 ]; then
    exit 7
fi
exit 0
STUB
chmod +x muts/bin/cat
(
    cd muts || exit 1
    rm -f count
    PATH=$PWD/bin:$PATH TMPDIR=$PWD/tmp MUT_COUNT=$PWD/count \
        "$TSH" inner.sh EIO/fail "Input/output error" empty none >inner.out 2>&1
)
if grep -q 'diag status-mismatch' muts/inner.out; then
    echo "status: rejected status-mismatch"
else
    echo "status: rejected without status-mismatch"
    sed 's/^/    /' muts/inner.out
    bad=1
fi
rm -rf muts mut.out
[ "$bad" = 0 ] || exit 1
