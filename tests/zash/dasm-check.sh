# Self-test for tools/dasm-check.sh on synthetic ASMDASM fixtures.
check="$TESTS/../tools/dasm-check.sh"

cat > good.s <<'EOF'
* Header comment
L00001   VLBB  24,0(2),6
         VFAEB 25,24,26,0
         VFENEB 25,24,26,0
         VSTRS 25,24,26,27,0
         VPKZR 24,25,24,31,6
         VCVBG 2,24,0,8
         SRST  2,3
EOF
MIN_VEC=5 "$TSH" "$check" good.s
echo "good=$?"

cat > bad.s <<'EOF'
         SRST  2,3
         SRST  2,3
         SRST  2,3
         CLST  2,3
         CLST  2,3
         VEVAL 24,25,26,27,0
EOF
MIN_VEC=5 "$TSH" "$check" bad.s 2>/dev/null
echo "bad=$?"
