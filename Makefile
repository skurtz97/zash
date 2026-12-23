# The build is build.lua: this passes `make TARGET NAME=value` on to it.
# GNU make only; `lua build.lua help` lists the targets.
goals := $(or $(MAKECMDGOALS),all)
.PHONY: $(goals)
.NOTPARALLEL:
$(goals): ; @lua build.lua $(MAKEOVERRIDES) $@
