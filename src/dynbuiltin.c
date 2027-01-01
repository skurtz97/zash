/**
 * @file dynbuiltin.c
 * @brief Generic dynamic loader for `.so` shell builtin plugins (`builtin -f`,
 *        `builtin -d`, `builtin -l`).
 *
 * Uses POSIX `dlopen()` / `dlsym()` / `dlclose()` on both Linux and z/OS
 * 64-bit XPLINK (where Language Environment calls `BPX4LOD` / `BPX4DEL`
 * underneath and handles XPLINK WSA initialization and symbol exports).
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef ZASH_FUZZ
#include <dlfcn.h>
#endif

#include "exec.h"
#include "shell.h"
#include "var.h"

#ifndef ZASH_PLUGINDIR
#define ZASH_PLUGINDIR "/usr/local/lib/zash"
#endif

/* ---- host API callbacks ---------------------------------------------- */

/** @brief Write raw bytes to shell stdout (`out1`). */
static void host_out_write(const char *buf, size_t len) {
    if (buf && len > 0)
        out_write(&out1, buf, len);
}

/** @brief Write a NUL-terminated string to shell stdout (`out1`). */
static void host_out_puts(const char *s) {
    if (s)
        out_puts(&out1, s);
}

/** @brief Formatted printf-style write to shell stdout (`out1`). */
static void host_out_printf(const char *fmt, ...) {
    char stack_buf[512];
    va_list ap;
    va_list ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(stack_buf, sizeof stack_buf, fmt, ap);
    va_end(ap);
    if (n >= 0 && (size_t)n < sizeof stack_buf) {
        out_write(&out1, stack_buf, (size_t)n);
    } else if (n > 0) {
        size_t need = (size_t)n + 1;
        char *heap = malloc(need);
        if (heap) {
            int m = vsnprintf(heap, need, fmt, ap2);
            if (m > 0)
                out_write(&out1, heap, (size_t)m < need ? (size_t)m : need - 1);
            free(heap);
        }
    }
    va_end(ap2);
}

/** @brief Emit a warning diagnostic through `sh_vwarn()`. */
static void host_warn(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    sh_vwarn(fmt, ap);
    va_end(ap);
}

/** @brief Look up a shell variable by name. */
static const char *host_var_get(const char *name) {
    if (!name || !*name)
        return nullptr;
    return var_get(name);
}

/** @brief Assign a shell variable by name. */
static void host_var_set(const char *name, const char *value) {
    if (!name || !is_name(name))
        return;
    var_set(name, value ? value : "", 0);
}

static const zash_host_api dyn_host_api = {
    .version = ZASH_BUILTIN_API_VERSION,
    .out_write = host_out_write,
    .out_puts = host_out_puts,
    .out_printf = host_out_printf,
    .warn = host_warn,
    .var_get = host_var_get,
    .var_set = host_var_set,
};

/* ---- dynamic module & entry registry --------------------------------- */

/** @brief One loaded shared-object module (reference-counted by entries). */
typedef struct dyn_mod {
    struct dyn_mod *next;
    void *handle;
    const zash_plugin_module *mod;
    char *path;
    size_t refs;
} dyn_mod;

/** @brief One registered dynamic builtin entry (`bi` first for casting). */
typedef struct dyn_entry {
    builtin bi;
    struct dyn_entry *next;
    zash_plugin_fn *pfn;
    char *name;
    const builtin *prev; /**< shadowed static builtin, if any */
    dyn_mod *mod;
} dyn_entry;

static_assert(offsetof(dyn_entry, bi) == 0,
              "dyn_entry.bi must be at offset 0 for builtin_invoke");

static dyn_mod *dyn_mods;
static dyn_entry *dyn_entries;

/**
 * @brief Invoke a static or dynamically loaded builtin.
 */
UNITY_STATIC int builtin_invoke(const builtin *bi, int argc, char **argv) {
    if (bi->flags & BI_DYNAMIC) {
        const dyn_entry *e = (const dyn_entry *)bi;
        return e->pfn(argc, argv, &dyn_host_api);
    }
    return bi->fn(argc, argv);
}

/** @brief Release one reference on `m`, closing the `.so` when refs hits 0. */
static void dyn_mod_unref(dyn_mod *m) {
    if (!m || m->refs == 0)
        return;
    m->refs--;
    if (m->refs > 0)
        return;
    dyn_mod **pp = &dyn_mods;
    while (*pp && *pp != m)
        pp = &(*pp)->next;
    if (*pp == m)
        *pp = m->next;
    if (m->mod && m->mod->fini)
        m->mod->fini();
#ifndef ZASH_FUZZ
    if (m->handle)
        (void)dlclose(m->handle);
#endif
    free(m->path);
    free(m);
}

/** @brief Remove one dynamically loaded builtin by name, restoring `prev`. */
static bool dyn_remove_one(const char *name) {
    dyn_entry **pp = &dyn_entries;
    while (*pp && !streq((*pp)->name, name))
        pp = &(*pp)->next;
    if (!*pp)
        return false;
    dyn_entry *e = *pp;
    *pp = e->next;
    (void)cmd_builtin_set(e->name, e->prev);
    dyn_mod *m = e->mod;
    free(e->name);
    free(e);
    dyn_mod_unref(m);
    return true;
}

#ifndef ZASH_FUZZ
/** @brief Try opening `<dir>/<base>` (and `<dir>/<base>.so` if no `.so`). */
static void *dyn_try_dir(const char *dir, size_t dlen, const char *base,
                         char *resolved, size_t rsz) {
    size_t blen = strlen(base);
    bool has_so = blen >= 3 && streq(base + blen - 3, ".so");
    int n = snprintf(resolved, rsz, "%.*s/%s", (int)dlen, dir, base);
    if (n > 0 && (size_t)n < rsz) {
        void *h = dlopen(resolved, RTLD_NOW | RTLD_LOCAL);
        if (h)
            return h;
    }
    if (!has_so) {
        n = snprintf(resolved, rsz, "%.*s/%s.so", (int)dlen, dir, base);
        if (n > 0 && (size_t)n < rsz) {
            void *h = dlopen(resolved, RTLD_NOW | RTLD_LOCAL);
            if (h)
                return h;
        }
    }
    return nullptr;
}

/** @brief Resolve and `dlopen()` a plugin module path. */
static void *dyn_open_module(const char *path, char *resolved, size_t rsz) {
    if (strchr(path, '/')) {
        snprintf(resolved, rsz, "%s", path);
        return dlopen(path, RTLD_NOW | RTLD_LOCAL);
    }
    const char *bpath = var_get("ZASH_BUILTIN_PATH");
    if (bpath && *bpath) {
        for (const char *p = bpath;;) {
            size_t len = strcspn(p, ":");
            const char *dir = len ? p : ".";
            size_t dlen = len ? len : 1;
            void *h = dyn_try_dir(dir, dlen, path, resolved, rsz);
            if (h)
                return h;
            if (!p[len])
                break;
            p += len + 1;
        }
    }
    void *h = dyn_try_dir(ZASH_PLUGINDIR, sizeof ZASH_PLUGINDIR - 1, path,
                          resolved, rsz);
    if (h)
        return h;
    snprintf(resolved, rsz, "%s", path);
    return dlopen(path, RTLD_NOW | RTLD_LOCAL);
}
#endif

/** @brief Validate a candidate builtin name from a plugin. */
static bool dyn_name_ok(const char *name) {
    if (!name || !*name)
        return false;
    return strchr(name, '/') == nullptr;
}

/**
 * @brief Load a `.so` builtin module and register all or selected builtins.
 *
 * @param path   Shared object path or module name.
 * @param nnames Number of specific builtin names requested (0 = all).
 * @param names  Specific builtin names to register when `nnames > 0`.
 * @return 0 on success, 1 on load/validation error.
 */
UNITY_STATIC int dynbuiltin_load(const char *path, int nnames, char **names) {
#ifdef ZASH_FUZZ
    (void)path;
    (void)nnames;
    (void)names;
    sh_warn("builtin: -f: dynamic builtins are disabled in fuzz builds");
    return 1;
#else
    int rc = 1;
    void *handle = nullptr;
    dyn_mod *m = nullptr;
    char resolved[1024] = {};

    if (!path || !*path) {
        sh_warn("builtin: -f: empty module path");
        goto cleanup;
    }

    handle = dyn_open_module(path, resolved, sizeof resolved);
    if (!handle) {
        const char *err = dlerror();
        sh_warn("builtin: %s: %s", path, err ? err : "dlopen failed");
        goto cleanup;
    }

    void *sym = dlsym(handle, "zash_plugin_register");
    if (!sym) {
        const char *err = dlerror();
        sh_warn("builtin: %s: missing zash_plugin_register: %s", path,
                err ? err : "not found");
        goto cleanup;
    }
    zash_plugin_register_fn *reg = nullptr;
    memcpy(&reg, &sym, sizeof reg);

    const zash_plugin_module *mod = reg(&dyn_host_api);
    if (!mod || mod->api_version != ZASH_BUILTIN_API_VERSION ||
        !mod->builtins || mod->count == 0) {
        sh_warn("builtin: %s: incompatible or empty plugin module", path);
        goto cleanup;
    }

    /* Validate every requested name (or every exported builtin) before
     * mutating the command table. */
    if (nnames > 0) {
        for (int i = 0; i < nnames; i++) {
            const zash_plugin_builtin *found = nullptr;
            for (size_t k = 0; k < mod->count; k++) {
                if (mod->builtins[k].name &&
                    streq(mod->builtins[k].name, names[i])) {
                    found = &mod->builtins[k];
                    break;
                }
            }
            if (!found || !found->fn || !dyn_name_ok(found->name)) {
                sh_warn("builtin: %s: no builtin '%s'", path, names[i]);
                goto cleanup;
            }
            const builtin *cur = cmd_builtin_get(found->name);
            if (cur && (cur->flags & BI_SPECIAL)) {
                sh_warn("builtin: %s: cannot override special builtin",
                        found->name);
                goto cleanup;
            }
        }
    } else {
        for (size_t k = 0; k < mod->count; k++) {
            const zash_plugin_builtin *b = &mod->builtins[k];
            if (!b->fn || !dyn_name_ok(b->name)) {
                sh_warn("builtin: %s: invalid builtin descriptor", path);
                goto cleanup;
            }
            const builtin *cur = cmd_builtin_get(b->name);
            if (cur && (cur->flags & BI_SPECIAL)) {
                sh_warn("builtin: %s: cannot override special builtin",
                        b->name);
                goto cleanup;
            }
        }
    }

    m = calloc(1, sizeof *m);
    if (!m) {
        sh_warn("builtin: out of memory");
        goto cleanup;
    }
    m->path = strdup(resolved[0] ? resolved : path);
    if (!m->path) {
        sh_warn("builtin: out of memory");
        goto cleanup;
    }
    m->handle = handle;
    m->mod = mod;
    handle = nullptr; /* owned by m now */
    m->next = dyn_mods;
    dyn_mods = m;

    size_t want = nnames > 0 ? (size_t)nnames : mod->count;
    for (size_t i = 0; i < want; i++) {
        const zash_plugin_builtin *def = nullptr;
        if (nnames > 0) {
            for (size_t k = 0; k < mod->count; k++) {
                if (mod->builtins[k].name &&
                    streq(mod->builtins[k].name, names[i])) {
                    def = &mod->builtins[k];
                    break;
                }
            }
        } else {
            def = &mod->builtins[i];
        }
        if (!def)
            continue;
        /* Replace any previously loaded dynamic builtin of the same name. */
        (void)dyn_remove_one(def->name);

        dyn_entry *e = calloc(1, sizeof *e);
        char *ncopy = strdup(def->name);
        if (!e || !ncopy) {
            free(e);
            free(ncopy);
            sh_warn("builtin: out of memory");
            goto cleanup;
        }
        e->name = ncopy;
        e->mod = m;
        e->pfn = def->fn;
        e->bi = (builtin){
            .name = e->name,
            .fn = nullptr,
            .flags =
                (def->flags & (BI_PURE | BI_WRITER | BI_FORK)) | BI_DYNAMIC,
        };
        e->prev = cmd_builtin_set(e->name, &e->bi);
        e->next = dyn_entries;
        dyn_entries = e;
        m->refs++;
    }

    rc = 0;

cleanup:
    if (rc != 0 && m && m->refs == 0) {
        /* Unlink and close unused module on partial/allocation failure. */
        m->refs = 1;
        dyn_mod_unref(m);
    }
    if (handle)
        (void)dlclose(handle);
    return rc;
#endif
}

/**
 * @brief Unload one or more dynamically loaded builtins by name.
 * @return 0 if all were unloaded, 1 if any name was not a dynamic builtin.
 */
UNITY_STATIC int dynbuiltin_unload(int nnames, char **names) {
    if (nnames <= 0) {
        sh_warn("usage: builtin -d name...");
        return 2;
    }
    int status = 0;
    for (int i = 0; i < nnames; i++) {
        if (!dyn_remove_one(names[i])) {
            sh_warn("builtin: %s: not a dynamically loaded builtin", names[i]);
            status = 1;
        }
    }
    return status;
}

/** @brief Print all active builtins, marking dynamically loaded ones. */
UNITY_STATIC void dynbuiltin_list(void) {
    for (size_t i = 0; i < nbuiltins; i++) {
        const builtin *cur = cmd_builtin_get(builtins[i].name);
        if (cur && !(cur->flags & BI_DYNAMIC))
            out_printf(&out1, "%s\n", builtins[i].name);
    }
    for (const dyn_entry *e = dyn_entries; e; e = e->next) {
        const char *mname = (e->mod && e->mod->mod && e->mod->mod->module_name)
                                ? e->mod->mod->module_name
                                : "plugin";
        out_printf(&out1, "%s [dynamic %s]\n", e->name, mname);
    }
}

/** @brief Pass every dynamically loaded builtin name to `fn`. */
UNITY_STATIC void dynbuiltin_each(void (*fn)(const char *, void *), void *arg) {
    for (const dyn_entry *e = dyn_entries; e; e = e->next)
        fn(e->name, arg);
}
