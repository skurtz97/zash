/**
 * @file test_plugin.c
 * @brief Test plugin (.so) exercising `zash`'s dynamic builtin loader ABI.
 */
#include <string.h>

#include "../../include/zash_builtin.h"

/** @brief Pure writer builtin: greets args and reads `$PLUG_TAG` if set. */
static int b_plug_hello(int argc, char **argv, const zash_host_api *api) {
    const char *tag = api->var_get("PLUG_TAG");
    if (tag && *tag)
        api->out_printf("[%s] ", tag);
    api->out_puts("hello");
    for (int i = 1; i < argc; i++)
        api->out_printf(" %s", argv[i]);
    api->out_write("\n", 1);
    return 0;
}

/** @brief Mutating builtin: sets a shell variable via `api->var_set`. */
static int b_plug_setvar(int argc, char **argv, const zash_host_api *api) {
    if (argc != 3) {
        api->warn("usage: plug_setvar name value");
        return 2;
    }
    api->var_set(argv[1], argv[2]);
    return 0;
}

static const zash_plugin_builtin test_builtins[] = {
    {"plug_hello", b_plug_hello, ZASH_BI_PURE | ZASH_BI_WRITER},
    {"plug_setvar", b_plug_setvar, 0},
};

static const zash_plugin_module test_module = {
    .api_version = ZASH_BUILTIN_API_VERSION,
    .module_name = "test_plugin",
    .builtins = test_builtins,
    .count = sizeof test_builtins / sizeof test_builtins[0],
    .fini = nullptr,
};

/** @brief Plugin registration entry point. */
ZASH_EXPORT const zash_plugin_module *
zash_plugin_register([[maybe_unused]] const zash_host_api *api) {
    return &test_module;
}
