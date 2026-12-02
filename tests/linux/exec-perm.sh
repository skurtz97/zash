# A command that exists but cannot be run is 126, not 127.  The file is
# found, so "not found" is the wrong message; the spec (R-CMD-4) says 126.
d=$PWD/bin
mkdir "$d"
printf 'x\n' >"$d/nox"
chmod 644 "$d/nox"
mkdir "$d/adir"
PATH=$d:$PATH
nox; echo "status=$?"
adir; echo "status=$?"
command -v nox; echo "command-v=$?"
