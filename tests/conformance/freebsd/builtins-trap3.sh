# trap refuses a signal that does not exist.
# From FreeBSD: bin/sh/tests/builtins/trap3.0 (see COPYRIGHT).

{
	trap '' garbage && exit 3
	trap - garbage && exit 3
	trap true garbage && exit 3
	trap '' 99999 && exit 3
	trap - 99999 && exit 3
	trap true 99999 && exit 3
} 2>/dev/null
exit 0
