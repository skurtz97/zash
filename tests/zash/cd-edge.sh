# cd, pwd, PWD and OLDPWD, CDPATH.
mkdir -p a/b/c real && ln -s real link
top=$(pwd -P)
cd a/b && pwd | sed "s|$top|TOP|"
cd .. && pwd | sed "s|$top|TOP|"
cd - >/dev/null && pwd | sed "s|$top|TOP|"
echo "$OLDPWD" | sed "s|$top|TOP|"
cd "$top"
cd link && pwd | sed "s|$top|TOP|" && pwd -P | sed "s|$top|TOP|"
cd -P . && pwd | sed "s|$top|TOP|"
cd "$top/link/.." && pwd | sed "s|$top|TOP|"
cd "$top"; cd -L link/.. && pwd | sed "s|$top|TOP|"
cd "$top"; CDPATH=$top/a cd b | sed "s|$top|TOP|"; pwd | sed "s|$top|TOP|"
cd "$top"; CDPATH=:$top/a cd b >/dev/null; pwd | sed "s|$top|TOP|"
cd "$top"; cd nonexistent 2>/dev/null; echo "missing=$?"
: >file; cd file 2>/dev/null; echo "notdir=$?"
(unset HOME; cd 2>/dev/null; echo "nohome=$?")
(HOME=$top/a; cd && pwd | sed "s|$top|TOP|")
cd "$top"; (unset OLDPWD; cd - 2>/dev/null; echo "nooldpwd=$?")
cd ""; echo "empty=$?"
