# cd and pwd in a directory whose name is longer than PATH_MAX.
# From FreeBSD: bin/sh/tests/builtins/cd2.0 (see COPYRIGHT).
# Changed: no mktemp, and z/OS cannot remove the current directory.

set -e

L=$(getconf PATH_MAX / 2>/dev/null) || L=4096
[ "$L" -lt 100000 ] 2>/dev/null || L=4096
L=$((L+100))
T=$PWD/sh-test
mkdir $T
trap 'cd /; rm -rf ${T}' 0
cd $T
D=$T
while [ ${#D} -lt $L ]; do
	mkdir veryverylongdirectoryname
	cd veryverylongdirectoryname
	D=$D/veryverylongdirectoryname
done
[ $(pwd | wc -c) -eq $((${#D} + 1)) ] # +\n
