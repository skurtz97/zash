# z/OS shell-native integrations: tag -q/-u, alloc -v/-q/-p, MVS test -s/-r/-w,
# and //DD:* globbing.
[ "$(command -v tag)" = tag ] || exit 77

q=$(printf '\047')
f="$PWD/tf"
e="$PWD/ef"
d="$PWD/td"
echo hello > "$f"
: > "$e"
mkdir -p "$d"

# tag -q and tag -u on a regular file and open descriptor.
tag -t -c ISO8859-1 "$f"
tag -q -t -c ISO8859-1 "$f"; echo "tag-q-ascii=$?"
tag -q -c 819 "$f"; echo "tag-q-819=$?"
tag -q -c IBM-1047 "$f"; echo "tag-q-ebcdic=$?"
exec 3<"$f"
tag -q -u 3 -c ISO8859-1; echo "tag-q-fd3=$?"
exec 3<&-
tag -b "$e"
tag -q -b "$e"; echo "tag-q-bin=$?"
tag -r "$e"
tag -q -r "$e"; echo "tag-q-raw=$?"

# alloc -v, alloc -q, alloc -p (forkless inside a function), and //DD:* glob.
alloc -v mydd "path(${q}${f}${q}) pathopts(ordonly)"
case "$mydd" in ZASH????) echo "alloc-v=ok" ;; *) echo "alloc-v=$mydd" ;; esac
alloc -q "$mydd"; echo "alloc-q-yes=$?"
dd_path() { alloc -p "$1"; }
got=$(dd_path "$mydd")
case "$got" in *tf) echo "alloc-p=ok" ;; *) echo "alloc-p=$got" ;; esac
test -e "//DD:$mydd"; echo "dd-file-e=$?"
test -f "//DD:$mydd"; echo "dd-file-f=$?"
test -d "//DD:$mydd"; echo "dd-file-d=$?"
test -s "//DD:$mydd"; echo "dd-file-s=$?"
test -r "//DD:$mydd"; echo "dd-file-r=$?"
for g in //DD:ZASH*; do
    [ "$g" = "//DD:$mydd" ] && echo "glob-dd=ok"
done
free "dd($mydd)"
alloc -q "$mydd"; echo "alloc-q-no=$?"

# Empty USS file and USS directory behind a DD.
alloc -v empdd "path(${q}${e}${q}) pathopts(ordonly)"
test -s "//DD:$empdd"; echo "dd-empty-s=$?"
free "dd($empdd)"

alloc -v dirdd "path(${q}${d}${q}) pathopts(ordonly)"
test -d "//DD:$dirdd"; echo "dd-dir-d=$?"
test -f "//DD:$dirdd"; echo "dd-dir-f=$?"
free "dd($dirdd)"
