# Patterns whose time grew with the cube of the value's length, or faster:
# with these values each took from seconds to hours.  The matcher now works
# on sets of positions and does not backtrack (src/pattern.c).
x=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
x=$x$x$x$x
x=$x$x$x$x$x

# The one fuzz-expand found, and its relatives.
y=${x//!(!(b))}; echo "not-not ${#y}"
y=${x//+(a)b}; echo "plus ${#y}"
y=${x//+(+(a))b}; echo "plus-plus ${#y}"
y=${x//*@(b|c)}; echo "star-one ${#y}"
y=${x//*!(a)c}; echo "star-not ${#y}"
y=${x//!(*b*)c}; echo "not-star ${#y}"
y=${x//!(b)*c}; echo "not-tail ${#y}"

# The same with something to find.
y=${x}b${x}b
z=${y//+(a)b/<>}; echo "$z"
z=${y##+(+(a))b}; echo "${#z}"
z=${y%%+(+(a)|b)}; echo "[$z]"
z=${y//!(*b*)b/-}; echo "$z"
z=${y/#*(a)/^}; echo "$z" | cut -c1-3
z=${y/%b*(a)b/$}; echo "${#z}"
case $x in +(+(a))b) echo bad ;; !(*!(*a))) echo ok ;; *) echo other ;; esac

# Each operator takes the longest or shortest match it should.
v=abcabcab
echo "${v#+(a|b|c)} ${v##+(a|b)} ${v%+(a|b|c)} ${v%%+(a|b)}"
echo "${v#!(a)} ${v##!(a)c} ${v%!(b)} ${v%%b!(c)} ${v//@(ab|abc)/.}"
echo "${v//?(a)b/.} ${v//*(x)/.} ${v//[!a]/.} ${v//b*a/.} ${v/+([bc])/.}"
echo "${v#[!b]} ${v##a[b]c*} ${v%\b} ${v%%c?b} ${v%%[cx]*} ${v%[cx]*}"
