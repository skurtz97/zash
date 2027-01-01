# z/OS external symbolic links via the Linux simulated MVS layer (mvs_sim.c).
[ "$(command -v sysinfo)" = sysinfo ] || exit 77 # needs ./build.sh mvs-paths-linux-asan
d="$PWD/extd"
mkdir -p "$d"
ln -s /nonexistent "$d/br14"
ln -s /nonexistent "$d/dangling"

ZASH_TEST_EXTLINK="$d/br14=IEFBR14" PATH="$d:$PATH" "$TSH" <<END
command -v br14 | sed "s|$d|<D>|g"
type br14 | sed "s|$d|<D>|g"
whence br14 | sed "s|$d|<D>|g"
whence -v br14 | sed "s|$d|<D>|g"
whence -a -v br14 | sed "s|$d|<D>|g"
command -v dangling >/dev/null 2>&1; echo "dangling_cmd=\$?"
type dangling >/dev/null 2>&1; echo "dangling_type=\$?"
END
