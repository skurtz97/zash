/**
 * @file prctl.c
 * @brief Dynamically loadable `prctl` builtin plugin (`prctl.so`).
 *
 * Exposes the five process/thread attributes supported by both Linux and
 * z/OS 3.1 `<sys/prctl.h>` (`BPX4PRC` under `_XPLATFORM_SOURCE`):
 *   - `PR_GET_NAME` / `PR_SET_NAME`
 *   - `PR_GET_PDEATHSIG` / `PR_SET_PDEATHSIG`
 *   - `PR_GET_CHILD_SUBREAPER` / `PR_SET_CHILD_SUBREAPER`
 *   - `PR_GET_NO_NEW_PRIVS` / `PR_SET_NO_NEW_PRIVS`
 *   - `PR_GET_DUMPABLE` / `PR_SET_DUMPABLE`
 */
#ifdef __MVS__
#define _XPLATFORM_SOURCE
#endif

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>

#include "../include/zash_builtin.h"

/** @brief Case-insensitive ASCII string comparison. */
static bool eq_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return false;
        a++;
        b++;
    }
    return *a == *b;
}

/** @brief Parse a signal name (`TERM`, `SIGTERM`, `NONE`, `0`) or number. */
static bool parse_sig(const char *s, int *out) {
    static const struct {
        const char *name;
        int sig;
    } sigs[] = {
        {"NONE", 0},       {"HUP", SIGHUP},   {"INT", SIGINT},
        {"QUIT", SIGQUIT}, {"KILL", SIGKILL}, {"USR1", SIGUSR1},
        {"USR2", SIGUSR2}, {"PIPE", SIGPIPE}, {"ALRM", SIGALRM},
        {"TERM", SIGTERM},
    };
    if (!s || !*s)
        return false;
    if ((s[0] == 'S' || s[0] == 's') && (s[1] == 'I' || s[1] == 'i') &&
        (s[2] == 'G' || s[2] == 'g'))
        s += 3;
    for (size_t i = 0; i < sizeof sigs / sizeof sigs[0]; i++) {
        if (eq_ci(s, sigs[i].name)) {
            *out = sigs[i].sig;
            return true;
        }
    }
    char *end = nullptr;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno || !end || *end != '\0' || v < 0 || v > 64)
        return false;
    *out = (int)v;
    return true;
}

/** @brief Parse a boolean 0/1 argument. */
static bool parse_bool01(const char *s, int *out) {
    if (!s)
        return false;
    if (strcmp(s, "0") == 0) {
        *out = 0;
        return true;
    }
    if (strcmp(s, "1") == 0) {
        *out = 1;
        return true;
    }
    return false;
}

/** @brief Print all five prctl attributes. */
static int prctl_show(const zash_host_api *api, bool parseable) {
    char name[17] = {};
    int pdeath = 0;
    int subreaper = 0;
    int nnp = prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0);
    int dumpable = prctl(PR_GET_DUMPABLE, 0, 0, 0, 0);
    bool have_name = prctl(PR_GET_NAME, name, 0, 0, 0) == 0;
    bool have_pdeath = prctl(PR_GET_PDEATHSIG, &pdeath, 0, 0, 0) == 0;
    bool have_sub = prctl(PR_GET_CHILD_SUBREAPER, &subreaper, 0, 0, 0) == 0;
    name[16] = '\0';

    if (parseable) {
        if (have_name)
            api->out_printf("PRCTL_NAME=%s\n", name);
        if (have_pdeath)
            api->out_printf("PRCTL_PDEATHSIG=%d\n", pdeath);
        if (have_sub)
            api->out_printf("PRCTL_SUBREAPER=%d\n", subreaper ? 1 : 0);
        if (nnp >= 0)
            api->out_printf("PRCTL_NO_NEW_PRIVS=%d\n", nnp ? 1 : 0);
        if (dumpable >= 0)
            api->out_printf("PRCTL_DUMPABLE=%d\n", dumpable);
        return 0;
    }
    if (have_name)
        api->out_printf("%-14s %s\n", "name", name);
    if (have_pdeath)
        api->out_printf("%-14s %d\n", "pdeathsig", pdeath);
    if (have_sub)
        api->out_printf("%-14s %d\n", "subreaper", subreaper ? 1 : 0);
    if (nnp >= 0)
        api->out_printf("%-14s %d\n", "no_new_privs", nnp ? 1 : 0);
    if (dumpable >= 0)
        api->out_printf("%-14s %d\n", "dumpable", dumpable);
    return 0;
}

/** @brief Print `prctl` usage diagnostic. */
static int prctl_usage(const zash_host_api *api) {
    api->warn("usage: prctl [-p] [-n name] [-P sig] [-s 0|1] [-N] [-D 0|1]");
    return 2;
}

/**
 * @brief The dynamically loaded `prctl` builtin.
 */
static int builtin_prctl(int argc, char **argv, const zash_host_api *api) {
    bool parseable = false;
    bool modified = false;
    const char *set_name = nullptr;
    bool has_pdeath = false;
    int set_pdeath = 0;
    bool has_sub = false;
    int set_sub = 0;
    bool set_nnp = false;
    bool has_dump = false;
    int set_dump = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--") == 0) {
            if (i + 1 < argc)
                return prctl_usage(api);
            break;
        }
        if (a[0] != '-' || a[1] == '\0')
            return prctl_usage(api);
        if (strcmp(a, "-p") == 0) {
            parseable = true;
        } else if (strcmp(a, "-N") == 0) {
            set_nnp = true;
            modified = true;
        } else if (strcmp(a, "-n") == 0) {
            if (++i >= argc || !argv[i][0] || strlen(argv[i]) > 15) {
                api->warn("prctl: -n requires a 1-15 character name");
                return 2;
            }
            set_name = argv[i];
            modified = true;
        } else if (strcmp(a, "-P") == 0) {
            if (++i >= argc || !parse_sig(argv[i], &set_pdeath)) {
                api->warn("prctl: invalid signal for -P");
                return 2;
            }
            has_pdeath = true;
            modified = true;
        } else if (strcmp(a, "-s") == 0) {
            if (++i >= argc || !parse_bool01(argv[i], &set_sub)) {
                api->warn("prctl: -s requires 0 or 1");
                return 2;
            }
            has_sub = true;
            modified = true;
        } else if (strcmp(a, "-D") == 0) {
            if (++i >= argc || !parse_bool01(argv[i], &set_dump)) {
                api->warn("prctl: -D requires 0 or 1");
                return 2;
            }
            has_dump = true;
            modified = true;
        } else {
            return prctl_usage(api);
        }
    }

    if (!modified)
        return prctl_show(api, parseable);

    if (set_name && prctl(PR_SET_NAME, set_name, 0, 0, 0) < 0) {
        api->warn("prctl: PR_SET_NAME: %s", strerror(errno));
        return 1;
    }
    if (has_pdeath && prctl(PR_SET_PDEATHSIG, set_pdeath, 0, 0, 0) < 0) {
        api->warn("prctl: PR_SET_PDEATHSIG: %s", strerror(errno));
        return 1;
    }
    if (has_sub && prctl(PR_SET_CHILD_SUBREAPER, set_sub, 0, 0, 0) < 0) {
        api->warn("prctl: PR_SET_CHILD_SUBREAPER: %s", strerror(errno));
        return 1;
    }
    if (has_dump && prctl(PR_SET_DUMPABLE, set_dump, 0, 0, 0) < 0) {
        api->warn("prctl: PR_SET_DUMPABLE: %s", strerror(errno));
        return 1;
    }
    if (set_nnp && prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) < 0) {
        api->warn("prctl: PR_SET_NO_NEW_PRIVS: %s", strerror(errno));
        return 1;
    }
    if (parseable)
        return prctl_show(api, true);
    return 0;
}

static const zash_plugin_builtin prctl_builtins[] = {
    {"prctl", builtin_prctl, ZASH_BI_FORK},
};

static const zash_plugin_module prctl_module = {
    .api_version = ZASH_BUILTIN_API_VERSION,
    .module_name = "prctl",
    .builtins = prctl_builtins,
    .count = sizeof prctl_builtins / sizeof prctl_builtins[0],
    .fini = nullptr,
};

/** @brief Plugin registration entry point. */
ZASH_EXPORT const zash_plugin_module *
zash_plugin_register([[maybe_unused]] const zash_host_api *api) {
    return &prctl_module;
}
