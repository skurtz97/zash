# z/OS: dirfd-relative file-tag updates via `__chattrat()` (`BPX4CRA`).
command -v chtag >/dev/null 2>&1 || exit 77

# 1. Tagging a file inside a normal subdirectory.
mkdir sub
printf 'hello\n' >sub/file
tag -t -c ISO8859-1 sub/file && tag sub/file | awk '{ print $1, $2, $3 }'
tag -b sub/file && tag sub/file | awk '{ print $1, $2, $3 }'
tag -r sub/file && tag sub/file | awk '{ print $1, $2, $3 }'

# 2. Tagging inside a mode 0311 (searchable, non-readable) directory and on a
#    mode 0000 (unreadable, unwritable) owned file via O_PATH + __chattrat().
mkdir sub311
printf 'x\n' >sub311/file
printf 'y\n' >sub311/noperm
chmod 0000 sub311/noperm
chmod 0311 sub311

tag -t -c ISO8859-1 sub311/file && tag sub311/file | awk '{ print $1, $2, $3 }'
tag -t -c IBM-1047 sub311/noperm && tag sub311/noperm | awk '{ print $1, $2, $3 }'
tag -r sub311/noperm && tag sub311/noperm | awk '{ print $1, $2, $3 }'

chmod 0700 sub311
chmod 0600 sub311/noperm

# 3. sys_fifo_tag() tags an untagged FIFO in a subdirectory via __chattrat().
mkfifo sub/p
/bin/cat <sub/p >sub/out &
echo "fifo-ok" >sub/p
wait
echo "fifo-data: $(cat sub/out)"
tag sub/p | awk '{ print $1, $2, $3 }'
