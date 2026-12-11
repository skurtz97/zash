# shellcheck disable=SC2016
# pushd, popd and dirs, bash's directory stack.  The output is bash's.
HOME=$PWD
mkdir -p a b c
cd ~ || exit 1
pushd a
pushd ../b
pushd ~/c
dirs
dirs -v
dirs -l -p | sed "s|$HOME|HOME|"
dirs +1
dirs -0
pushd +2
pwd | sed "s|$HOME|HOME|"
pushd
pwd | sed "s|$HOME|HOME|"
popd +1
popd -n
popd
pwd | sed "s|$HOME|HOME|"
popd; echo "empty=$?"
pushd; echo "noother=$?"
pushd -n ~/a
dirs
dirs -c
dirs
pushd nosuch 2>/dev/null; echo "missing=$?"
pushd +5 2>/dev/null; echo "range=$?"
popd +x 2>/dev/null; echo "badarg=$?"
dirs -x 2>/dev/null; echo "badopt=$?"
cd ~ || exit 1

# A subshell's stack is its own.
(pushd a >/dev/null; dirs)
dirs

# How every zopen package's .env sources its dependencies (.depsenv): it
# takes the pushd branch when `type echo` reads as bash's and [[ ]] works,
# as both do here.  Without pushd the cd never happened, `. ./.env`
# re-sourced the package's own .env, and the shell recursed until it ran
# out of CPU.
mkdir -p z/pkg/pkg z/dep/dep
cat >z/pkg/pkg/.env <<'EOF'
echo "pkg .env in ${PWD##*/z/}"
if [ -f .depsenv ] && [ -z "$ZOPEN_SOURCING_DEPS" ]; then
  ZOPEN_SOURCING_DEPS=1
  . ./.depsenv
fi
if [ -n "$ZOPEN_SOURCING_DEPS" ]; then
  unset ZOPEN_SOURCING_DEPS
fi
EOF
cat >z/pkg/pkg/.depsenv <<'EOF'
if [ -f "../..//dep/dep/.env" ]; then
  if [[ $(type echo) == 'echo is a shell builtin' ]]; then
    pushd "../..//dep/dep" >/dev/null
    . ./.env
    popd >/dev/null
  else
    cd "../..//dep/dep" && . ./.env; cd - >/dev/null
  fi
fi
EOF
echo 'echo "dep .env in ${PWD##*/z/}"' >z/dep/dep/.env
cd z/pkg/pkg && . ./.env
echo "back in ${PWD##*/z/}"

# Edge cases: -n on swap/rotate, +1abc dir name, and -- option terminator.
cd ~ || exit 1
dirs -c
mkdir -p +1abc +0
pushd -n ~/a
pushd -n ~/b
pushd -n
pwd | sed "s|$HOME|HOME|"
pushd -n +1
pwd | sed "s|$HOME|HOME|"
dirs -c
pushd +1abc
popd >/dev/null
pushd -- +0
dirs --
popd -- -n 2>/dev/null; echo "popd-endopt=$?"
dirs -c
cd ~ || exit 1
