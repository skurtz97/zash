false | true; echo $?
set -o pipefail
false | true; echo $?
true | false | true; echo $?
(exit 3) | (exit 4) | true; echo $?
(exit 3) | (exit 4); echo $?
true | true; echo $?
set +o pipefail
false | true; echo $?
set -o | grep pipefail
set -o pipefail; set -e
false | true
echo not-reached
