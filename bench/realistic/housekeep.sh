#!/bin/sh
# Config-driven log housekeeping, the job a cron entry runs every night:
# read an INI file, then for each application count its errors, rotate
# the logs that are over their size limit, keep only N generations,
# and raise alerts against per-application thresholds.
#
# Exercises an INI parser in pure shell (parameter expansion trimming,
# case on sections and keys), globbing, mv/rm/wc/grep per file,
# subshells that cd, test operators, and string building for the report.
set -u
cat >house.ini <<'EOF'
# nightly housekeeping
[global]
keep = 3
maxsize = 6000   # bytes
alert = 40

[app:payments]
maxsize = 4000
alert = 25
[app:ledger]
keep = 2
[app:gateway]
alert = 60
  [app:batch]
maxsize=9000
[app:reports]
[app:audit]
keep = 5
alert = 10
EOF

# Lay out each application's logs: a few days each, growing in size.
mklogs() {
    app=$1 days=$2 lines=$3
    mkdir -p "logs/$app"
    d=1
    while [ $d -le "$days" ]; do
        awk -v app="$app" -v d="$d" -v n="$lines" 'BEGIN {
            for (i = 1; i <= n * d; i++) {
                lvl = ((i + d) % 9 == 0) ? "ERROR" : ((i % 4 == 0) ? "WARN" : "INFO")
                printf "2026-12-%02d %s %s request %d done\n", d, app, lvl, i
            }
        }' >"logs/$app/day$d.log"
        d=$((d + 1))
    done
}
mklogs payments 6 30
mklogs ledger 5 25
mklogs gateway 7 40
mklogs batch 4 60
mklogs reports 3 20
mklogs audit 8 12

trim() {
    t=$1
    while :; do
        case $t in
        ' '* | '	'*) t=${t#?} ;;
        *' ' | *'	') t=${t%?} ;;
        *) break ;;
        esac
    done
}

apps=
sect=
while IFS= read -r line; do
    line=${line%%#*}
    trim "$line"
    line=$t
    case $line in
    '') continue ;;
    '['*']')
        sect=${line#?}
        sect=${sect%?}
        case $sect in app:*) apps="$apps ${sect#app:}" ;; esac
        continue
        ;;
    *=*) ;;
    *) echo "house.ini: bad line: $line" >&2; continue ;;
    esac
    trim "${line%%=*}"
    key=$t
    trim "${line#*=}"
    val=$t
    case $sect in
    global) eval "g_$key=\$val" ;;
    app:*) eval "a_${sect#app:}_$key=\$val" ;;
    esac
done <house.ini

# A setting for an application, or the global one.
conf() {
    eval "v=\${a_$1_$2:-\$g_$2}"
}

alerts=
rotated=0
removed=0
total_err=0
eval "set -- $apps"
for app do
    conf "$app" keep
    keep=$v
    conf "$app" maxsize
    max=$v
    conf "$app" alert
    limit=$v
    errs=0
    for f in "logs/$app"/day*.log; do
        n=$(grep -c ERROR "$f")
        errs=$((errs + n))
        size=$(wc -c <"$f")
        if [ $((size)) -gt "$max" ]; then
            # Shift the generations up, dropping what falls off the end.
            g=$keep
            [ -f "$f.$g" ] && rm -f "$f.$g" && removed=$((removed + 1))
            while [ $g -gt 1 ]; do
                p=$((g - 1))
                [ -f "$f.$p" ] && mv "$f.$p" "$f.$g"
                g=$p
            done
            mv "$f" "$f.1"
            : >"$f"
            rotated=$((rotated + 1))
        fi
    done
    # Generations beyond `keep` per application, oldest days first.
    gens=$(cd "logs/$app" && ls | grep -c '\.log\.')
    while [ "$gens" -gt "$keep" ]; do
        old=$(cd "logs/$app" && ls | grep '\.log\.' | sort | head -1)
        rm -f "logs/$app/$old"
        removed=$((removed + 1))
        gens=$((gens - 1))
    done
    total_err=$((total_err + errs))
    state=ok
    if [ $errs -gt "$limit" ]; then
        state=ALERT
        alerts="$alerts$app($errs>$limit) "
    fi
    printf '%-9s keep=%s max=%-5s alert=%-3s errors=%-4d %s\n' \
        "$app" "$keep" "$max" "$limit" "$errs" "$state"
done

left=0
bytes=0
for f in logs/*/*; do
    left=$((left + 1))
    s=$(wc -c <"$f")
    bytes=$((bytes + s))
done
echo "rotated $rotated, removed $removed, files left $left, bytes left $bytes"
echo "errors $total_err"
if [ -n "$alerts" ]; then
    echo "alerts: $alerts"
else
    echo "alerts: none"
fi
rm -rf logs house.ini
