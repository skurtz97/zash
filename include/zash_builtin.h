/**
 * @file zash_builtin.h
 * @brief Public C23 ABI for dynamically loadable `zash` builtin plugins (.so).
 *
 * A plugin shared library exports a single symbol:
 *
 *     ZASH_EXPORT const zash_plugin_module *
 *     zash_plugin_register(const zash_host_api *api);
 *
 * Plugins write output and diagnostics exclusively through the `zash_host_api`
 * callbacks so they work without reverse symbol exports on both Linux and
 * z/OS 64-bit XPLINK, and so pure writers participate in forkless command
 * substitution (`$(...)`).
 */
#ifndef ZASH_BUILTIN_H
#define ZASH_BUILTIN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Current host/plugin ABI version. */
enum : uint32_t {
    ZASH_BUILTIN_API_VERSION = 1u,
};

/** @brief Capability flags a loadable builtin may declare. */
enum : unsigned {
    /** Builtin has no side effects outside its output (safe in forkless
     *  command substitution when paired with ZASH_BI_WRITER). */
    ZASH_BI_PURE = 1u << 1,
    /** Builtin writes only via `api->out_*` and `api->warn`, never raw FDs. */
    ZASH_BI_WRITER = 1u << 3,
    /** Builtin mutates process/shell state that cannot be undone in a
     *  forkless subshell. */
    ZASH_BI_FORK = 1u << 4,
};

#if defined(__GNUC__) || defined(__clang__)
#define ZASH_EXPORT __attribute__((visibility("default")))
#else
#define ZASH_EXPORT
#endif

/** @brief Host callback table supplied by `zash` to every plugin. */
typedef struct zash_host_api {
    uint32_t version; /**< ZASH_BUILTIN_API_VERSION */
    void (*out_write)(const char *buf, size_t len);
    void (*out_puts)(const char *s);
    void (*out_printf)(const char *fmt, ...);
    void (*warn)(const char *fmt, ...);
    const char *(*var_get)(const char *name);
    void (*var_set)(const char *name, const char *value);
} zash_host_api;

/** @brief Entry signature for a dynamically loaded builtin command. */
typedef int zash_plugin_fn(int argc, char **argv, const zash_host_api *api);

/** @brief Descriptor for one builtin exported by a plugin module. */
typedef struct zash_plugin_builtin {
    const char *name;
    zash_plugin_fn *fn;
    unsigned flags;
} zash_plugin_builtin;

/** @brief Module descriptor returned by `zash_plugin_register()`. */
typedef struct zash_plugin_module {
    uint32_t api_version; /**< must equal ZASH_BUILTIN_API_VERSION */
    const char *module_name;
    const zash_plugin_builtin *builtins;
    size_t count;
    void (*fini)(void); /**< optional teardown hook called before dlclose() */
} zash_plugin_module;

/** @brief Signature of the exported `zash_plugin_register` symbol. */
typedef const zash_plugin_module *
zash_plugin_register_fn(const zash_host_api *api);

/** @brief Entry point exported by every `zash` builtin plugin `.so`. */
ZASH_EXPORT const zash_plugin_module *
zash_plugin_register(const zash_host_api *api);

#ifdef __cplusplus
}
#endif

#endif
