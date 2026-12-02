# z/OS: csi_parse() decodes a Catalog Search Interface work area.
tools=${TESTS:-.}/../build/zos-tools
[ -x "$tools/csi-ascii" ] || exit 77

echo "-- ASCII build"
"$tools/csi-ascii"
