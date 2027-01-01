# Dynamic loadable .so builtins (builtin -f, -d, -l).
helper=$(command -v now 2>/dev/null || true)
plug=${helper%/*}/test_plugin.so
[ -f "$plug" ] || exit 77

# Load all builtins from test_plugin.so.
builtin -f "$plug" || exit 1
plug_hello world
PLUG_TAG=abc plug_hello one two

# Forkless command substitution (ZASH_BI_PURE | ZASH_BI_WRITER).
got=$(plug_hello from sub)
echo "sub=$got"

# Shell variable mutation via api->var_set.
plug_setvar MY_PLUG_VAR ok42
echo "var=$MY_PLUG_VAR"

# Discovery via builtin, command -v, type, builtin -l.
builtin plug_hello via_builtin
command -v plug_hello
builtin -l | grep -q '^plug_hello \[dynamic test_plugin\]$' && echo "listed=ok"

# Unload one, keep the other.
builtin -d plug_setvar
command -v plug_setvar >/dev/null 2>&1 || echo "unloaded_setvar=ok"
plug_hello still_here

# Unload the last builtin (closes module), then selectively load only plug_hello.
builtin -d plug_hello
command -v plug_hello >/dev/null 2>&1 || echo "unloaded_hello=ok"
builtin -f "$plug" plug_hello
plug_hello selective
command -v plug_setvar >/dev/null 2>&1 || echo "not_loaded_setvar=ok"
builtin -d plug_hello

# Error cases.
builtin -f /nonexistent/plugin.so 2>/dev/null; echo "missing_so=$?"
builtin -f "$plug" nonexistent_name 2>/dev/null; echo "missing_name=$?"
builtin -d not_dynamic 2>/dev/null; echo "unload_bad=$?"
builtin -d echo 2>/dev/null; echo "unload_static=$?"
