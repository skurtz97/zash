# z/OS: BPX4FCT F_CLOSFD (sys_close_range) in spawn_dsn_writer() for
# background external commands writing to 1 or 2 MVS DD outputs.
q=$(printf '\047')
f1="$PWD/out1"
f2="$PWD/out2"
f3="$PWD/out3"
: > "$f1"
: > "$f2"
: > "$f3"

alloc -v dd1 "path(${q}${f1}${q}) pathopts(ordwr,ocreat,otrunc) pathmode(sirusr,siwusr)"
alloc -v dd2 "path(${q}${f2}${q}) pathopts(ordwr,ocreat,otrunc) pathmode(sirusr,siwusr)"
alloc -v dd3 "path(${q}${f3}${q}) pathopts(ordwr,ocreat,otrunc) pathmode(sirusr,siwusr)"

# Single staged DD output in background (nkeep == 1)
/bin/echo "zos bg single" > "//DD:$dd1" &
wait
cat < "//DD:$dd1"

# Two simultaneous staged DD outputs in background (nkeep == 2)
/bin/sh -c 'echo zos_bg_out; echo zos_bg_err >&2' > "//DD:$dd2" 2> "//DD:$dd3" &
wait
cat < "//DD:$dd2"
cat < "//DD:$dd3"

# Background DD output inside command substitution (drops inherited pipe ends)
res=$(/bin/echo "zos bg cmdsub" > "//DD:$dd1" & wait; echo cmdsub_done)
echo "$res"
cat < "//DD:$dd1"

free "dd($dd1)" "dd($dd2)" "dd($dd3)"
