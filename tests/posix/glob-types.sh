# Globbing with entry types (sys_dir_next): trailing slashes, multi-component
# descent, markdirs, symlinks to dirs/files, and broken symlinks.
mkdir dir_a dir_b
: > dir_a/x.txt
: > file1.txt
: > file2.dat
ln -s dir_a lnk_dir
ln -s file1.txt lnk_file
ln -s nope lnk_broken

echo "-- trailing slash"
printf '%s\n' */
echo "-- double slash"
printf '%s\n' *//
echo "-- multi-component"
printf '%s\n' */*.txt
echo "-- markdirs on"
set -o markdirs
printf '%s\n' *
echo "-- markdirs off"
set +o markdirs
printf '%s\n' *
