echo $LINENO
echo ${LINENO}

echo $LINENO
f() {
  echo $LINENO
}
f
nonexistent_cmd_ln
echo "${u?custom}"
echo not-reached
