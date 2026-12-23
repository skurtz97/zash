# The vector searches, copies and number conversions of src/vector.h against
# plain C, at every alignment and up to the end of a page.
command -v simd-test >/dev/null || exit 77
simd-test >/dev/null
echo "simd-test=$?"
