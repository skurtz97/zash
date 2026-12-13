# Errors and statuses from FreeBSD's suite, most of them POSIX.1-2024.

# case: an empty item reached through ;& keeps the last command's status.
case x in x) false ;& y) esac
echo "case ;& into empty: $?"
case x in x) ;& y) esac
echo "case empty: $?"

# read from a closed descriptor is an error (over 1), not end of input.
read x <&- 2>/dev/null
echo "read <&-: $?"

# cd "" is an error; with -e a failed cd is over 1.
cd "" 2>/dev/null; echo "cd empty: $?"
cd -Pe /nonexistent/dir 2>/dev/null; echo "cd -Pe missing: $?"
cd /nonexistent/dir 2>/dev/null; echo "cd missing: $?"

# A read-only variable assigned before a regular utility: the utility does
# not run and the script goes on (POSIX 2.8.1); before a special builtin
# the script ends.
readonly ro=0
ro=1 echo "not run" 2>/dev/null; echo "regular: $? ro=$ro"
ro=1 command : 2>/dev/null; echo "command special: $?"
(ro=1 :; echo "not reached") 2>/dev/null; echo "special: $?"

# An unknown option to a special builtin ends the script; pwd takes no
# operands.
(trap -y; echo "not reached") 2>/dev/null; echo "trap -y: $?"
pwd extra 2>/dev/null; echo "pwd extra: $?"
