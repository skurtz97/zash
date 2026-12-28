#!/bin/sh
# Can z/OS check out every tracked file?
#
#   ci/check-attributes.sh
#
# zopen's Git converts a file from UTF-8 to its zos-working-tree-encoding
# when it checks it out, and stops the whole checkout at the first
# character that encoding lacks.  Linux ignores the attribute, so nothing
# here fails when someone types a dash from the wrong row of the keyboard:
# the z/OS build does, after the merge.  This makes the same conversion.
#
# It also holds .gitattributes to what zopen documents
# (https://zopen.community/Guides/GitOnZOS): every file is `binary` or
# names its encoding, and git-encoding, which zopen's Git does not read,
# is not used.
#
# It reads what is staged, not the working tree, so it answers for the
# commit about to be made.
set -eu

cd "$(git rev-parse --show-toplevel)"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
trap 'exit 130' INT TERM

if git grep --cached -n 'git-encoding' -- .gitattributes; then
    echo "check-attributes: zopen's Git does not read git-encoding" >&2
    exit 1
fi

# path TAB encoding, or path TAB binary
git ls-files | git check-attr --cached --stdin binary zos-working-tree-encoding |
    awk '
        {
            value = $NF
            attr = $(NF - 1); sub(/:$/, "", attr)
            path = $0; sub(/: [^ ]+: [^ ]+$/, "", path)
        }
        attr == "binary" { bin[path] = (value == "set"); next }
        { print path "\t" (bin[path] ? "binary" : value) }
    ' >"$tmp/files"

# ASCII converts to every encoding, so convert only the files that hold
# something else, and one line of ASCII for each encoding named.  A Git built
# without PCRE cannot tell them apart (status 128): convert them all.
rc=0
LC_ALL=C git grep --cached -lP '[^\x00-\x7F]' >"$tmp/other" 2>/dev/null || rc=$?
[ "$rc" -le 1 ] || git ls-files >"$tmp/other"

tab=$(printf '\t')
bad=0
encs=' '
nl='
'
other=$(cat "$tmp/other")
n=0
while IFS=$tab read -r path enc; do
    n=$((n + 1))
    case $enc in
    binary) continue ;;
    unspecified | unset | set)
        echo "$path: no zos-working-tree-encoding" >&2
        bad=$((bad + 1))
        continue
        ;;
    esac
    case $encs in
    *" $enc "*) ;;
    *)
        encs="$encs$enc "
        if ! echo ASCII | iconv -f UTF-8 -t "$enc" >/dev/null 2>&1; then
            echo "$path: iconv does not know $enc" >&2
            bad=$((bad + 1))
        fi
        ;;
    esac
    case $nl$other$nl in
    *"$nl$path$nl"*) ;;
    *) continue ;;
    esac
    git cat-file blob ":$path" >"$tmp/blob"
    if ! iconv -f UTF-8 -t "$enc" <"$tmp/blob" >"$tmp/out" 2>/dev/null ||
        ! iconv -f "$enc" -t UTF-8 <"$tmp/out" | cmp -s - "$tmp/blob"; then
        echo "$path: cannot be converted from UTF-8 to $enc" >&2
        LC_ALL=C grep -n '[^ -~[:space:]]' "$tmp/blob" | head -3 >&2 || :
        bad=$((bad + 1))
    fi
done <"$tmp/files"

if [ "$n" -eq 0 ]; then
    echo "check-attributes: no tracked files" >&2
    exit 1
fi
if [ "$bad" -ne 0 ]; then
    echo "check-attributes: $bad of $n files cannot be checked out on z/OS" >&2
    exit 1
fi
echo "check-attributes: $n files ok"
