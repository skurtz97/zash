# codegen: what the compiler made of a program (tools/codegen.c).
#
# tools/codegen/ has two builds of src/boom.c, made on z/OS 3.1 with
# Open XL 2.2 as tools/codegen/build.sh makes them, and what LE and IPCS
# wrote of its crash: in deref(), a leaf, which LE puts down to middle().
C=${CODEGEN:-$TESTS/../build/zos-tools/codegen}
D=$TESTS/tools/codegen
[ -x "$C" ] || exit 77

echo "== top"
"$C" top -s loops "$D/new"
echo "== show, by function and by line"
"$C" show "$D/new" middle
"$C" show "$D/new" boom.c:5
echo "== opt"
"$C" opt "$D/new"
"$C" opt "$D/new" middle
echo "== diff"
"$C" diff "$D/old" "$D/new"
"$C" diff "$D/old" "$D/new" middle
"$C" diff "$D/old" "$D/new" deref
echo "== dump: a CEEDUMP, and IPCS on a system dump"
"$C" dump "$D/new" "$D/ceedump"
"$C" dump "$D/new" "$D/ipcs"
echo "== a dump of another build"
sed 's/5A001000/58001000/' "$D/ceedump" >other
"$C" dump "$D/new" other
echo "status $?"
echo "== bench"
# results was written by hand, with "new" for the build that has counters.
"$C" bench "$D/new" "$D/old" "$D/new" "$D/results"
"$C" bench -a "$D/new" "$D/old" "$D/new" "$D/results" | tail -5
echo "== mistakes"
"$C" show "$D/new" iddle 2>err
echo "status $?"
sed "s|$D/||" err
echo 'call -1 1' >results
"$C" bench "$D/new" "$D/old" "$D/new" results
echo "status $?"
"$C" top nowhere
echo "status $?"