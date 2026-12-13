# A subshell does not keep the script open: nothing at descriptor 10 or
# above.  z/OS refuses `ulimit -n` below an open descriptor, so there the
# held script made `ulimit -n 9` fail in every subshell.
(ulimit -n 9 && echo "ulimit: ok")
(
	n=0
	p=$(sh -c 'echo $PPID')
	if [ -d "/proc/$p/fd" ]; then
		for f in /proc/"$p"/fd/*; do
			case ${f##*/} in
			[1-9][0-9]*) n=$((n + 1)) ;;
			esac
		done
	fi
	echo "high descriptors: $n"
)
