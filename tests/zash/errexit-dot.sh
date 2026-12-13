# errexit is off inside a dot file whose status is tested, as for eval
# (bash and ksh agree; dash exits).
set -e
echo 'false; echo dot-after-false' > dotfile
. ./dotfile || echo "dot || ...: survived"
! . ./dotfile
echo end
