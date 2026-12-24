# A pattern below a directory that cannot be read.
# From FreeBSD: bin/sh/tests/expansion/pathname4.0 (see COPYRIGHT).
# Changed: the scratch directory is the runner's, not mktemp's.

failures=0

check() {
	testcase=$1
	expect=$2
	eval "set -- $testcase"
	actual="$*"
	if [ "$actual" != "$expect" ]; then
		failures=$((failures+1))
		printf '%s\n' "For $testcase, expected $expect actual $actual"
	fi
}

set -e
T=$PWD/sh-test
mkdir $T
trap 'rm -rf $T' 0
cd -P $T

mkdir !!a
touch !!a/fff

chmod u-r .
check '!!a/ff*' '!!a/fff'
chmod u+r .

exit $((failures != 0))
