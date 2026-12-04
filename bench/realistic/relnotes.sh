#!/bin/sh
# Release notes from a commit log: find the last tag, bump the version
# by the kinds of change since it, group the conventional-commit
# subjects by type and scope, wrap long lines, count who did what, and
# print Markdown.
#
# Exercises read loops with IFS, prefix and suffix stripping, case on
# patterns, semver arithmetic, word-by-word line wrapping in shell,
# tr/sort/uniq pipelines, and here-documents with substitutions.
set -u
awk 'BEGIN {
    split("feat fix docs perf refactor test fix feat chore fix", types, " ")
    split("parser exec redir jobs expand trap var builtin", scopes, " ")
    split("ana bo cy dee eli", who, " ")
    split("handle quote nested pipeline signal here-document assignment field split status error redirection prompt history alias", w, " ")
    for (i = 1; i <= 900; i++) {
        t = types[i % 10 + 1]
        s = scopes[i % 8 + 1]
        subj = w[i % 14 + 1] " " w[(i * 3) % 14 + 1] " in " w[(i * 7) % 14 + 1] " when the " w[(i * 5) % 14 + 1] " is " w[(i * 11) % 14 + 1]
        if (i % 13 == 0) subj = subj " and the " w[(i * 2) % 14 + 1] " that follows a " w[(i * 9) % 14 + 1] " inside a " w[(i * 4) % 14 + 1]
        bang = (i % 157 == 0) ? "!" : ""
        printf "%07x|%s|%s(%s)%s: %s\n", i * 2654435761 % 268435456, who[i % 5 + 1], t, s, bang, subj
        if (i == 300) printf "%07x|ana|tag: v1.4.2\n", 1234567
        if (i % 61 == 0) printf "%07x|bo|Merge branch topic-%d\n", i, i
    }
}' >git.log

# The newest tag is the last one in the log (oldest first).
tag=$(grep '|tag: ' git.log | tail -1)
tag=${tag##*tag: v}
IFS=. read -r major minor patch <<EOF
$tag
EOF

since=0
breaking=0 feats=0 fixes=0 other=0 merges=0
seen_tag=0
: >changes.txt
while IFS='|' read -r sha author subject; do
    case $subject in
    'tag: '*) seen_tag=1; continue ;;
    'Merge '*) merges=$((merges + 1)); continue ;;
    esac
    [ $seen_tag -eq 1 ] || continue
    since=$((since + 1))
    head=${subject%%:*}
    text=${subject#*: }
    type=${head%%\(*}
    scope=${head#*\(}
    scope=${scope%%\)*}
    case $head in *'!') breaking=$((breaking + 1)) ;; esac
    case $type in
    feat) feats=$((feats + 1)) ;;
    fix) fixes=$((fixes + 1)) ;;
    *) other=$((other + 1)); continue ;;
    esac
    printf '%s|%s|%s|%s\n' "$type" "$scope" "$text" "$sha" >>changes.txt
    printf '%s\n' "$author" >>authors.txt
done <git.log

if [ $breaking -gt 0 ]; then
    major=$((major + 1)) minor=0 patch=0
elif [ $feats -gt 0 ]; then
    minor=$((minor + 1)) patch=0
else
    patch=$((patch + 1))
fi
version=$major.$minor.$patch

# Wrap text at a width, continuation lines indented.
wrap() {
    width=$1
    shift
    out=
    line=
    for w do
        if [ -z "$line" ]; then
            line=$w
        elif [ $((${#line} + 1 + ${#w})) -le "$width" ]; then
            line="$line $w"
        else
            out="$out$line
"
            line="    $w"
        fi
    done
    printf '%s%s\n' "$out" "$line"
}

cat <<EOF
# Release v$version

Changes since v$tag: $since commits ($feats features, $fixes fixes,
$other other, $breaking breaking), $merges merges not listed.

EOF

for type in feat fix; do
    case $type in feat) title=Features ;; fix) title=Fixes ;; esac
    echo "## $title"
    grep "^$type|" changes.txt | cut -d'|' -f2 | sort -u >scopes.txt
    while read -r scope; do
        n=$(grep -c "^$type|$scope|" changes.txt)
        echo
        echo "### $scope ($n)"
        grep "^$type|$scope|" changes.txt | cut -d'|' -f3 | sort | uniq -c |
            sort -k1,1nr -k2 | head -4 | while read -r count text; do
            if [ "$count" -gt 1 ]; then text="$text (x$count)"; fi
            set -f
            eval "set -- $(printf '%s\n' "$text" | sed 's/[^ ][^ ]*/"&"/g')"
            set +f
            wrap 60 - "$@"
        done
    done <scopes.txt
    echo
done

echo "## Contributors"
sort authors.txt | uniq -c | sort -k1,1nr -k2 | while read -r n who; do
    printf '%s\n' "- $who ($n)"
done
echo
echo "## Most used words"
cut -d'|' -f3 changes.txt | tr ' ' '\n' | grep -v '^$' | sort | uniq -c |
    sort -k1,1nr -k2 | head -6 | while read -r n w; do
    printf '%s=%d ' "$w" "$n"
done
echo
rm -f git.log changes.txt authors.txt scopes.txt
