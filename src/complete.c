/**
 * @file complete.c
 * @brief Finding what could complete the word under the cursor.
 *
 * Used by the built-in line editor for the Tab key.  The kind of word
 * decides where candidates come from:
 *
 * - a word beginning with `$` completes to a variable name;
 * - the first word of a command, if it has no `/`, completes to an
 *   alias, function, builtin or a program found in `PATH`;
 * - a word beginning with `//` completes to an MVS name, on z/OS (or
 *   with a test catalog elsewhere. See sys_posix.c):
 *   - `//'HLQ.PART` and `"//'HLQ.PART` return full data set names from a
 *     single Catalog Search Interface call, sorted closest to the typed
 *     pattern first (exact match, fewest qualifiers, shortest name, then
 *     alphabetical), with short-lived caching to avoid repeated CAS calls;
 *   - `//'DSN(MEM` completes a member of a PDS;
 *   - `//DD:NA` completes an allocated DD name;
 *   A bare `//NAME` is not an MVS name: it would mean guessing the
 *   user's high-level qualifier, and zash does not guess.
 * - anything else completes to a file name. A directory candidate ends
 *   in `/` so that the next Tab continues inside it.
 *
 * Candidates are whole replacements for the word, without shell quoting;
 * the editor adds backslashes when it inserts one.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "exec.h"
#include "var.h"
#include "interact.h"
#include "sys.h"
#include "charset.h"

/** @brief A growing list of candidate strings. */
typedef struct candidates {
    char **list;
    int count;
    size_t cap;
} candidates;

/**
 * @brief Add a candidate made of two pieces.
 * @param c    The list.
 * @param head First piece (for example a directory prefix).
 * @param tail Second piece.
 */
static void add(candidates *c, const char *head, const char *tail) {
    GROW_ARRAY(c->list, c->cap, (size_t)c->count + 1, 32);
    size_t hl = strlen(head);
    size_t tl = strlen(tail);
    char *s = xmalloc(hl + tl + 2);
    memcpy(s, head, hl + 1);
    memcpy(s + hl, tail, tl + 1);
    c->list[c->count++] = s;
}

/** @brief Does `s` start with the first `n` bytes of `prefix`? */
static bool has_prefix(const char *s, const char *prefix, size_t n) {
    return !strncmp(s, prefix, n);
}

/** @brief Build `dir/name` in the scratch arena (avoiding a double slash). */
static char *join_dir_name(const char *dir, const char *name) {
    strbuf path;
    sb_init(&path, &scratch);
    sb_puts(&path, dir);
    if (path.len && path.s[path.len - 1] != '/')
        sb_putc(&path, '/');
    sb_puts(&path, name);
    return sb_cstr(&path);
}

/**
 * @brief Add the entries of one directory that start with a prefix.
 *
 * @param c       The list.
 * @param dir     Directory to read ("" means the current directory).
 * @param shown   The directory as the user typed it, prepended to each
 *                candidate (it may be "~/..." while `dir` is expanded).
 * @param prefix  What the file name must start with.
 * @param execs   true to accept only executable regular files (command
 *                completion from PATH) and to add bare names.
 */
static void add_files(candidates *c, const char *dir, const char *shown,
                      const char *prefix, bool execs) {
    sys_dir d;
    if (!sys_dir_open(&d, *dir ? dir : ".", true))
        return;
    size_t plen = strlen(prefix);
    const char *name;
    sys_dir_type dtype;
    while ((name = sys_dir_next(&d, &dtype)) != nullptr) {
        if (!has_prefix(name, prefix, plen))
            continue;
        if (name[0] == '.' &&
            (plen == 0 || streq(name, ".") || streq(name, "..")))
            continue;
        if (execs) {
            if (dtype == SYS_DT_DIR || dtype == SYS_DT_OTHER)
                continue;
            if (dtype == SYS_DT_EXTL) {
                add(c, "", name);
                continue;
            }
            arena_marker mark = arena_mark(&scratch);
            const char *path = join_dir_name(dir, name);
            bool ok = dtype == SYS_DT_REG ? access(path, X_OK) == 0
                                          : is_exec_file(path);
            if (ok)
                add(c, "", name);
            arena_release(&scratch, mark);
        } else {
            add(c, shown, name);
            bool is_dir = dtype == SYS_DT_DIR;
            if (dtype == SYS_DT_LNK || dtype == SYS_DT_UNKNOWN) {
                arena_marker mark = arena_mark(&scratch);
                struct stat st;
                is_dir = stat(join_dir_name(dir, name), &st) == 0 &&
                         S_ISDIR(st.st_mode);
                arena_release(&scratch, mark);
            }
            if (is_dir) {
                /* mark a directory with a trailing slash */
                char *s = c->list[c->count - 1];
                size_t n = strlen(s);
                s[n] = '/';
                s[n + 1] = '\0';
            }
        }
    }
    sys_dir_close(&d);
}

/** @brief Context for the name-collecting callbacks below. */
typedef struct name_ctx {
    candidates *c;
    const char *prefix;
    size_t plen;
    const char *head; /**< Prepended to each name ("$" for variables). */
} name_ctx;

/** @brief Callback: add a name if it starts with the wanted prefix. */
static void add_name(const char *name, void *arg) {
    const name_ctx *x = arg;
    if (has_prefix(name, x->prefix, x->plen))
        add(x->c, x->head, name);
}

/**
 * @brief Collect command names that start with a prefix.
 * @param c      The list.
 * @param prefix What the name must start with.
 */
static void add_commands(candidates *c, const char *prefix) {
    name_ctx x = {c, prefix, strlen(prefix), ""};
    for (size_t i = 0; i < nbuiltins; i++)
        add_name(builtins[i].name, &x);
    dynbuiltin_each(add_name, &x);
    func_each(add_name, &x);
    alias_each(add_name, &x);
    const char *path = var_get("PATH");
    for (const char *p = path ? path : "";;) {
        size_t len = *p ? strcspn(p, ":") : 0;
        arena_marker mark = arena_mark(&scratch);
        add_files(c, len ? arena_strndup(&scratch, p, len) : ".", "", prefix,
                  true);
        arena_release(&scratch, mark);
        if (!p[len])
            break;
        p += len + 1;
    }
}

/* ---- MVS names ---------------------------------------------------------- */

/** @brief Most candidates one MVS listing may add (bounds memory). */
static constexpr int MVS_MAX_CANDIDATES = 1024;

/** @brief TTL (ms) for reusing the last CSI query without re-hitting CAS. */
static constexpr long CSI_CACHE_TTL_MS = 5000;

/**
 * @brief Short-lived cache of the last CSI catalog search.
 *
 * Repeated Tab presses on the same prefix, or narrowing a non-truncated
 * prefix while typing, are answered from memory with zero CAS calls.
 */
typedef struct csi_cache {
    char filter[MVS_DSN_MAX + 1]; /**< CSI filter key sent */
    char prefix[MVS_DSN_MAX + 1]; /**< user's uppercase pattern */
    char **names;                 /**< raw data set names returned by CSI */
    int count;
    size_t cap;
    bool truncated;
    bool valid;
    struct timespec ts;
} csi_cache;

static csi_cache cat_cache;

/** @brief Release the cached CSI catalog results. */
UNITY_STATIC void complete_cache_clear(void) {
    if (!SYS_MVS)
        return;
    for (int i = 0; i < cat_cache.count; i++)
        free(cat_cache.names[i]);
    free(cat_cache.names);
    cat_cache = (csi_cache){};
}

/** @brief Callback for sys_catalog_list(): append raw names to cat_cache. */
static void cache_add(const char *name, [[maybe_unused]] char type, void *arg) {
    csi_cache *cc = arg;
    if (cc->count >= MVS_MAX_CANDIDATES)
        return;
    size_t n = strlen(name);
    if (n == 0 || n > MVS_DSN_MAX)
        return;
    GROW_ARRAY(cc->names, cc->cap, (size_t)cc->count + 1, 64);
    char *copy = xmalloc(n + 1);
    memcpy(copy, name, n + 1);
    cc->names[cc->count++] = copy;
}

/** @brief True if `cat_cache` is still fresh (< CSI_CACHE_TTL_MS old). */
static bool cache_fresh(const struct timespec *now) {
    if (!cat_cache.valid)
        return false;
    long ms = timespec_diff_ms(*now, cat_cache.ts);
    return ms >= 0 && ms < CSI_CACHE_TTL_MS;
}

/** @brief Uppercase pattern active during cmp_mvs_dsn() qsort(). */
static char sort_pat[MVS_DSN_MAX + 1];
static size_t sort_pat_len;

/** @brief Count qualifier separators ('.') in `s[0..n)`. */
static size_t count_dots(const char *s, size_t n) {
    size_t d = 0;
    for (size_t i = 0; i < n; i++)
        d += s[i] == '.';
    return d;
}

/**
 * @brief Order full MVS data set candidates closest to the user's pattern:
 *        1. exact match to the typed pattern first,
 *        2. fewest qualifiers (shallowest depth) first,
 *        3. shortest data set name first,
 *        4. alphabetical tie-breaker (keeps duplicates adjacent for dedup).
 */
static int cmp_mvs_dsn(const void *a, const void *b) {
    const char *sa = *(char *const *)a;
    const char *sb = *(char *const *)b;
    size_t la = strlen(sa);
    size_t lb = strlen(sb);
    const char *na = la >= 4 ? sa + 3 : sa;
    const char *nb = lb >= 4 ? sb + 3 : sb;
    size_t nla = la >= 4 ? la - 4 : la;
    size_t nlb = lb >= 4 ? lb - 4 : lb;

    bool ea = nla == sort_pat_len && memcmp(na, sort_pat, nla) == 0;
    bool eb = nlb == sort_pat_len && memcmp(nb, sort_pat, nlb) == 0;
    if (ea != eb)
        return ea ? -1 : 1;

    size_t da = count_dots(na, nla);
    size_t db = count_dots(nb, nlb);
    if (da != db)
        return da < db ? -1 : 1;

    if (nla != nlb)
        return nla < nlb ? -1 : 1;

    return strcmp(sa, sb);
}

/**
 * @brief Context for collecting MVS names (see mvs_add()).
 */
typedef struct mvs_ctx {
    candidates *c;
    const char *head;   /**< prepended to each candidate: "//'" */
    const char *prefix; /**< what the name must start with (unless wildcard) */
    size_t plen;
    const char *tail; /**< appended to a final candidate: "'" or "" */
    bool member;      /**< names are members: "DSN(" is in head */
    bool wildcard;    /**< prefix has CSI wildcards; CSI already filtered */
} mvs_ctx;

/**
 * @brief Is this a high-level qualifier (A-Z, 0-9, @ # $ -)?
 * @param p   Its first character (already folded to upper case).
 * @param len Its length.
 */
static bool hlq_ok(const char *p, size_t len) {
    if (len == 0 || len > 8)
        return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)p[i];
        if (!(isupper(c) || isdigit(c) || c == '@' || c == '#' || c == '$' ||
              c == '-'))
            return false;
    }
    return true;
}

/**
 * @brief Callback for the MVS listings: add one candidate.
 *
 * Catalog names are returned whole (no collapsing to one qualifier at a
 * time): MVS catalogs are flat B-trees indexed by full data set name, so a
 * single 8 KB CSI search returns up to 162 complete names in one CAS trip.
 */
static void mvs_add(const char *name, [[maybe_unused]] char type, void *arg) {
    mvs_ctx *x = arg;
    if (x->c->count >= MVS_MAX_CANDIDATES)
        return;
    if (!x->wildcard && !has_prefix(name, x->prefix, x->plen))
        return;
    char buf[MVS_DSN_MAX + 3];
    size_t n = strlen(name);
    if (n > MVS_DSN_MAX)
        return;
    memcpy(buf, name, n);
    if (x->member)
        buf[n++] = ')';
    buf[n] = '\0';
    strbuf sb;
    arena_marker mark = arena_mark(&scratch);
    sb_init(&sb, &scratch);
    sb_puts(&sb, x->head);
    sb_puts(&sb, buf);
    sb_puts(&sb, x->tail);
    add(x->c, "", sb_cstr(&sb));
    arena_release(&scratch, mark);
}

/**
 * @brief Complete an MVS name: the typed word starts with `//`.
 *
 * Everything typed is folded to upper case before searching, as MVS
 * names are. The candidates replace the word whole.
 *
 * @param c         Receives the candidates.
 * @param typed     The word with its shell quoting removed.
 * @param truncated Set to true if the single CSI call hit its work-area limit.
 * @param dsn_out   Set to true when completing full data set names (sorted by
 *                  closeness to `sort_pat`), false for members or DD names.
 * @return false if there is no catalog to ask (not z/OS, no test
 *         catalog), so that the word completes as a file name instead.
 */
/**
 * @brief Complete an uppercase MVS dataset or `DSN(MEMBER)` pattern using the
 *        cached CSI catalog / PDS directory lookup.
 */
static void add_mvs_dsn(candidates *c, const char *p, const char *head,
                        const char *tail, bool *truncated, bool *dsn_out) {
    *dsn_out = false;
    if (!sys_has_catalog())
        return;
    if (*p == '\0')
        return; /* nothing typed: every name in the catalog matches */
    size_t plen = strlen(p);
    if (plen > MVS_DSN_MAX)
        return; /* too long for a name: no candidates */
    mvs_ctx x = {.c = c, .head = head, .tail = tail};
    const char *paren = strchr(p, '(');
    if (paren) {
        /* A member: list the PDS directory. */
        const char *dsn = arena_strndup(&scratch, p, (size_t)(paren - p));
        if (!mvs_dsn_ok(dsn))
            return;
        strbuf hb;
        sb_init(&hb, &scratch);
        sb_puts(&hb, head);
        sb_put(&hb, p, (size_t)(paren + 1 - p));
        x.head = sb_cstr(&hb);
        x.prefix = paren + 1;
        x.plen = strlen(x.prefix);
        x.member = true;
        (void)sys_pds_members(dsn, mvs_add, &x);
        return;
    }
    /*
     * Single CSI call for the whole subtree under the typed pattern.
     *
     * Nothing is searched until a high-level qualifier is complete: `SKURTZ.`
     * and no less.  A generic first qualifier (`SK*`) would make Catalog
     * Management resolve aliases across multiple catalogs.
     */
    const char *dot = strchr(p, '.');
    if (!dot || !hlq_ok(p, (size_t)(dot - p)))
        return;
    x.prefix = p;
    x.plen = plen;
    x.wildcard = strpbrk(p, "*%") != nullptr;
    memcpy(sort_pat, p, plen + 1);
    sort_pat_len = plen;
    *dsn_out = true;

    char filter[MVS_DSN_MAX + 8];
    if (plen >= 3 && streq(p + plen - 3, ".**")) {
        snprintf(filter, sizeof filter, "%s", p);
    } else if (p[plen - 1] == '.') {
        if (plen + 2 <= MVS_DSN_MAX)
            snprintf(filter, sizeof filter, "%s**", p);
        else if (plen + 1 <= MVS_DSN_MAX)
            snprintf(filter, sizeof filter, "%s*", p);
        else
            return;
    } else {
        const char *last_dot = strrchr(p, '.');
        size_t qlen = strlen(last_dot + 1);
        bool ends_star = p[plen - 1] == '*';
        if (!ends_star && qlen < 8 && plen + 4 <= MVS_DSN_MAX)
            snprintf(filter, sizeof filter, "%s*.**", p);
        else if ((ends_star || qlen == 8) && plen + 3 <= MVS_DSN_MAX)
            snprintf(filter, sizeof filter, "%s.**", p);
        else if (!ends_star && qlen < 8 && plen + 1 <= MVS_DSN_MAX)
            snprintf(filter, sizeof filter, "%s*", p);
        else
            snprintf(filter, sizeof filter, "%s", p);
    }

    struct timespec now = {};
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    bool hit = false;
    if (cache_fresh(&now)) {
        if (streq(filter, cat_cache.filter)) {
            hit = true;
            *truncated = cat_cache.truncated;
        } else if (!cat_cache.truncated && !x.wildcard &&
                   !strpbrk(cat_cache.prefix, "*%") &&
                   has_prefix(p, cat_cache.prefix, strlen(cat_cache.prefix))) {
            hit = true;
            *truncated = false;
        }
    }
    if (!hit) {
        complete_cache_clear();
        bool trunc = false;
        if (sys_catalog_list(filter, cache_add, &cat_cache, &trunc)) {
            snprintf(cat_cache.filter, sizeof cat_cache.filter, "%s", filter);
            snprintf(cat_cache.prefix, sizeof cat_cache.prefix, "%s", p);
            cat_cache.truncated = trunc;
            cat_cache.ts = now;
            cat_cache.valid = true;
            *truncated = trunc;
        } else {
            complete_cache_clear();
            return;
        }
    }
    for (int i = 0; i < cat_cache.count; i++)
        mvs_add(cat_cache.names[i], 0, &x);
}

static bool add_mvs(candidates *c, const char *typed, bool *truncated,
                    bool *dsn_out) {
    if (!sys_has_catalog())
        return false;
    char up[MVS_DSN_MAX + 24] = {};
    size_t len = strlen(typed);
    if (len < 2 || typed[0] != '/' || typed[1] != '/')
        return false;
    if (len >= sizeof up)
        return true; /* too long to be a name: no candidates */
    simd_ascii_upper(up, typed, len + 1);
    const char *p = up + 2;
    mvs_ctx x = {.c = c, .tail = ""};
    if (STR_PREFIX(p, "DD:")) {
        x.head = arena_strndup(&scratch, typed, 5);
        x.prefix = p + 3;
        x.plen = strlen(x.prefix);
        (void)sys_dd_names(mvs_add, &x);
        return true;
    }
    /* Only a quoted name is one: `//'SYS1.MA`.  A bare `//NAME` would
     * need the user's high-level qualifier guessed, and zash does not. */
    if (*p != '\'')
        return true;
    add_mvs_dsn(c, p + 1, "//'", "'", truncated, dsn_out);
    return true;
}

/* ---- programmable completion specs (`complete` builtin + ZOAU) ------- */

typedef enum comp_action : uint8_t {
    CA_NONE = 0,
    CA_DSN,
    CA_DD,
    CA_FILE,
    CA_COMMAND,
    CA_VAR,
    CA_WORDLIST,
} comp_action;

typedef struct compspec {
    char *cmd;
    comp_action action;
    char *words; /**< space-separated list for CA_WORDLIST */
} compspec;

static compspec *cspecs;
static size_t ncspecs;
static size_t capcspecs;
static bool cspecs_inited;

/** The Z Open Automation Utilities, which take data set names. */
static const char *const zoau_default_cmds[] = {
    "dcat", "dcp", "ddiff", "decho",  "dgrep",  "dhead", "dinfo", "dls",
    "dmv",  "drm", "dtail", "dtouch", "dunzip", "dzip",  "jsub",
};

/** @brief Install or replace a completion specification for `cmd`. */
static void compspec_set(const char *cmd, comp_action act, const char *words) {
    for (size_t i = 0; i < ncspecs; i++) {
        if (streq(cspecs[i].cmd, cmd)) {
            free(cspecs[i].words);
            cspecs[i].action = act;
            cspecs[i].words = words ? xstrdup(words) : nullptr;
            return;
        }
    }
    GROW_ARRAY(cspecs, capcspecs, ncspecs + 1, 32);
    cspecs[ncspecs++] = (compspec){
        .cmd = xstrdup(cmd),
        .action = act,
        .words = words ? xstrdup(words) : nullptr,
    };
}

/** @brief Populate default completion specs (including ZOAU commands on z/OS).
 */
static void compspec_init(void) {
    if (cspecs_inited)
        return;
    cspecs_inited = true;
    for (size_t i = 0; SYS_MVS && i < ARRAY_LEN(zoau_default_cmds); i++)
        compspec_set(zoau_default_cmds[i], CA_DSN, nullptr);
}

static const compspec *compspec_find(const char *cmd) {
    compspec_init();
    for (size_t i = 0; i < ncspecs; i++) {
        if (streq(cspecs[i].cmd, cmd))
            return &cspecs[i];
    }
    return nullptr;
}

/** @brief Remove any completion specification registered for `cmd`. */
static void compspec_remove(const char *cmd) {
    compspec_init();
    for (size_t i = 0; i < ncspecs; i++) {
        if (streq(cspecs[i].cmd, cmd)) {
            free(cspecs[i].cmd);
            free(cspecs[i].words);
            cspecs[i] = cspecs[--ncspecs];
            return;
        }
    }
}

/** @brief What `complete -A` takes. */
static const struct {
    const char *name;
    comp_action action;
    bool mvs; /**< asks the catalog or the DD list, so z/OS only */
} actions[] = {
    {"dsn", CA_DSN, true},    {"dd", CA_DD, true},
    {"file", CA_FILE, false}, {"command", CA_COMMAND, false},
    {"var", CA_VAR, false},
};

static const char *action_name(comp_action a) {
    for (size_t i = 0; i < ARRAY_LEN(actions); i++) {
        if (actions[i].action == a)
            return actions[i].name;
    }
    return "";
}

/** @brief The action of that name, or CA_NONE. */
static comp_action action_find(const char *name) {
    for (size_t i = 0; i < ARRAY_LEN(actions); i++) {
        if ((SYS_MVS || !actions[i].mvs) && streq(actions[i].name, name))
            return actions[i].action;
    }
    return CA_NONE;
}

/** @brief Print a single completion specification in reusable command form. */
static void compspec_print_one(const compspec *cs) {
    if (cs->action == CA_WORDLIST)
        out_printf(&out1, "complete -W '%s' %s\n", cs->words ? cs->words : "",
                   cs->cmd);
    else
        out_printf(&out1, "complete -A %s %s\n", action_name(cs->action),
                   cs->cmd);
}

/**
 * @brief `complete` builtin: register, list, or remove command completions.
 *
 * Usage:
 *   complete -W "w1 w2 ..." cmd ...
 *   complete -A dsn|dd|file|command|var cmd ...
 *   complete -p [cmd ...]
 *   complete -r [cmd ...]
 */
UNITY_STATIC int builtin_complete(int argc, char **argv) {
    compspec_init();
    comp_action act = CA_NONE;
    const char *words = nullptr;
    bool list = false;
    bool remove = false;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (streq(argv[i], "--")) {
            i++;
            break;
        }
        if (streq(argv[i], "-p")) {
            list = true;
        } else if (streq(argv[i], "-r")) {
            remove = true;
        } else if (streq(argv[i], "-W")) {
            if (++i >= argc) {
                sh_warn("complete: -W requires an argument");
                return 2;
            }
            act = CA_WORDLIST;
            words = argv[i];
        } else if (streq(argv[i], "-A")) {
            if (++i >= argc) {
                sh_warn("complete: -A requires an action");
                return 2;
            }
            act = action_find(argv[i]);
            if (act == CA_NONE) {
                sh_warn("complete: unknown action '%s'", argv[i]);
                return 2;
            }
        } else {
            sh_warn("complete: unknown option '%s'", argv[i]);
            return 2;
        }
    }
    if (remove) {
        if (i >= argc) {
            for (size_t k = 0; k < ncspecs; k++) {
                free(cspecs[k].cmd);
                free(cspecs[k].words);
            }
            ncspecs = 0;
        } else {
            for (; i < argc; i++)
                compspec_remove(argv[i]);
        }
        return 0;
    }
    if (list || (act == CA_NONE && i >= argc)) {
        if (i >= argc) {
            for (size_t k = 0; k < ncspecs; k++)
                compspec_print_one(&cspecs[k]);
        } else {
            int rc = 0;
            for (; i < argc; i++) {
                const compspec *cs = compspec_find(argv[i]);
                if (cs)
                    compspec_print_one(cs);
                else
                    rc = 1;
            }
            return rc;
        }
        return 0;
    }
    if (act == CA_NONE || i >= argc) {
        sh_warn("usage: complete [-p | -r | -W words | -A action] [cmd ...]");
        return 2;
    }
    for (; i < argc; i++)
        compspec_set(argv[i], act, words);
    return 0;
}

/** @brief Complete a bare data set or DD name, for `-A dsn` and `-A dd`. */
static bool apply_mvs_spec(const compspec *cs, candidates *c, const char *w,
                           bool *mvs_out, bool *truncated, bool *dsn_out) {
    bool dsn = cs->action == CA_DSN;
    /* Options or UNIX paths still fall back to normal file completion. */
    if (dsn && (w[0] == '-' || strchr(w, '/')))
        return false;
    char up[MVS_DSN_MAX + 24] = {};
    size_t len = strlen(w);
    if (len >= (dsn ? sizeof up : 16))
        return true;
    simd_ascii_upper(up, w, len + 1);
    if (dsn) {
        add_mvs_dsn(c, up, "", "", truncated, dsn_out);
        *mvs_out = true;
        return true;
    }
    mvs_ctx x = {.c = c, .head = "", .tail = "", .prefix = up, .plen = len};
    (void)sys_dd_names(mvs_add, &x);
    return true;
}

/** @brief Apply a registered compspec to the current argument word. */
static bool apply_compspec(const compspec *cs, candidates *c, const char *w,
                           bool *mvs_out, bool *truncated, bool *dsn_out) {
    if (!cs)
        return false;
    switch (cs->action) {
    case CA_DSN:
    case CA_DD:
        return SYS_MVS && apply_mvs_spec(cs, c, w, mvs_out, truncated, dsn_out);
    case CA_COMMAND:
        add_commands(c, w);
        return true;
    case CA_VAR: {
        name_ctx x = {c, w, strlen(w), ""};
        var_each(add_name, &x);
        return true;
    }
    case CA_WORDLIST: {
        size_t wlen = strlen(w);
        const char *p = cs->words ? cs->words : "";
        while (*p) {
            while (*p && isspace((unsigned char)*p))
                p++;
            const char *s = p;
            while (*p && !isspace((unsigned char)*p))
                p++;
            size_t len = (size_t)(p - s);
            if (len >= wlen && !strncmp(s, w, wlen))
                add(c, "", arena_strndup(&scratch, s, len));
        }
        return true;
    }
    case CA_FILE:
    case CA_NONE:
        return false;
    }
    return false;
}

/**
 * @brief Find the candidates for the word that ends at the cursor.
 *
 * The line is scanned from its start so that quotes and backslashes are
 * understood: the word begins after the last unquoted blank or operator.
 *
 * @param line   The line being edited (need not be NUL-terminated).
 * @param cursor Offset of the cursor.
 * @param out    Receives the sorted candidates, the offset where the
 *               word starts and whether it starts inside quotes.  Free
 *               it with complete_free().
 */
UNITY_STATIC void complete_line(const char *line, size_t cursor,
                                completion *out) {
    arena_marker mark = arena_mark(&scratch);
    strbuf typed; /* the word with its quoting removed */
    sb_init(&typed, &scratch);
    const char *cmd_name = nullptr;
    size_t start = 0;
    char quote = 0;
    bool word_quoted = false;
    bool command = true;      /* the typed is in command position */
    bool next_command = true; /* ... and so would a typed starting now be */
    for (size_t i = 0; i < cursor; i++) {
        char ch = line[i];
        if (quote) {
            if (ch == quote)
                quote = 0;
            else
                sb_putc(&typed, ch);
            continue;
        }
        if (ch == '\\' && i + 1 < cursor) {
            sb_putc(&typed, line[++i]);
            continue;
        }
        if (ch == '\'' || ch == '"') {
            quote = ch;
            if (i == start) {
                word_quoted = true;
                start = i + 1;
            }
            continue;
        }
        if (strchr(" \t\n;&|()<>", ch)) {
            if (ch == ';' || ch == '&' || ch == '|' || ch == '(' ||
                ch == '\n') {
                next_command = true;
                cmd_name = nullptr;
            } else if (ch == '<' || ch == '>') {
                next_command = false;
            } else if (typed.len) {
                if (command)
                    cmd_name = arena_strndup(&scratch, typed.s, typed.len);
                next_command = false; /* a blank after a typed */
            }
            typed.len = 0;
            start = i + 1;
            word_quoted = false;
            command = next_command;
            continue;
        }
        if (!typed.len && !word_quoted)
            command = next_command;
        sb_putc(&typed, ch);
    }
    if (!quote)
        word_quoted = false; /* the quotes closed: treat as a plain typed */
    const char *w = sb_cstr(&typed);

    candidates c = {};
    bool truncated = false;
    bool mvs_dsn = false;
    const char *slash = strrchr(w, '/');
    /* Inside a quote only if it opened the word: "//'SYS1.MA, not //'SY. */
    bool mvs = SYS_MVS && w[0] == '/' && w[1] == '/' &&
               (!quote || word_quoted) && quote != '\'' &&
               add_mvs(&c, w, &truncated, &mvs_dsn);
    if (mvs) {
        /* candidates added */
    } else if (w[0] == '$' && !slash) {
        name_ctx x = {&c, w + 1, strlen(w + 1), "$"};
        var_each(add_name, &x);
    } else if (command && !slash && w[0] != '~') {
        if (*w)
            add_commands(&c, w);
    } else if (!command && cmd_name &&
               apply_compspec(compspec_find(cmd_name), &c, w, &mvs, &truncated,
                              &mvs_dsn)) {
        /* programmable completion candidates added */
    } else {
        /* Split into the directory as word and the name prefix. */
        size_t dlen = slash ? (size_t)(slash - w) + 1 : 0;
        const char *shown = arena_strndup(&scratch, w, dlen);
        const char *dir = shown;
        const char *home = var_get("HOME");
        if (shown[0] == '~' && shown[1] == '/' && home) {
            strbuf sb;
            sb_init(&sb, &scratch);
            sb_puts(&sb, home);
            sb_puts(&sb, shown + 1);
            dir = sb_cstr(&sb);
        }
        add_files(&c, dir, shown, w + dlen, false);
    }
    if (c.count) {
        qsort(c.list, (size_t)c.count, sizeof *c.list,
              SYS_MVS && mvs_dsn ? cmp_mvs_dsn : sh_cmp_str);
        int k = 1; /* drop duplicates (a builtin that is also in PATH) */
        for (int i = 1; i < c.count; i++) {
            if (!streq(c.list[i], c.list[k - 1]))
                c.list[k++] = c.list[i];
            else
                free(c.list[i]);
        }
        c.count = k;
    }
    *out = (completion){
        c.list, c.count,   start, word_quoted, word_quoted ? quote : 0,
        mvs,    truncated,
    };
    arena_release(&scratch, mark);
}

/**
 * @brief Free the result of complete_line().
 * @param c The completion.
 */
UNITY_STATIC void complete_free(completion *c) {
    for (int i = 0; i < c->count; i++)
        free(c->list[i]);
    free(c->list);
    *c = (completion){};
}

/**
 * @brief A completion candidate, escaped for insertion into the line.
 * @param s      The candidate.
 * @param n      Bytes of it to use.
 * @param quoted The word began inside quotes.
 * @return The text to insert, for free().
 */
UNITY_STATIC char *complete_escaped(const char *s, size_t n, bool quoted) {
    char *out = xmalloc(n * 2 + 1);
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        /* A leading `~` or `$` is what the user asked for, not a
         * metacharacter to quote. */
        if (!quoted && strchr(" \t\n;&|<>()$`\\\"'*?[#~=%", s[i]) &&
            !(i == 0 && (s[i] == '~' || s[i] == '$')))
            out[k++] = '\\';
        out[k++] = s[i];
    }
    out[k] = '\0';
    return out;
}

/**
 * @brief The part of a completion candidate worth showing in a list.
 * @param name A candidate, possibly a path, possibly ending in "/".
 * @return Its last path component (keeping a directory's final "/").
 */
static const char *candidate_base(const char *name) {
    size_t n = strlen(name);
    for (size_t i = n > 1 ? n - 1 : 0; i-- > 0;) {
        if (name[i] == '/')
            return name + i + 1;
    }
    return name;
}

/**
 * @brief Write a candidate as the terminal should show it.
 *
 * A file name is whatever bytes readdir() returned: a file called
 * `x<ESC>[2Jz` would otherwise drive the terminal (clear the screen, move
 * the cursor) as the list is printed.  A control byte is shown as `^X`, as
 * the line editor shows one in the line being edited.
 *
 * @param out Where to write, or nullptr to measure only.
 * @param s   The name.
 * @return Bytes written, which is also its width on screen.
 */
static size_t shown_name(char *out, const char *s) {
    size_t n = 0;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (iscntrl(c)) {
            if (out) {
                out[n] = '^';
                out[n + 1] = (char)(c ^ 0x40);
            }
            n += 2;
        } else {
            if (out)
                out[n] = (char)c;
            n++;
        }
    }
    return n;
}

/**
 * @brief One screenful of candidates in ls-style column-major order.
 *
 * Columns run top-to-bottom, then left-to-right across the terminal.
 *
 * @param c         The candidates.
 * @param cols      Terminal width.
 * @param rows      Terminal height.
 * @param offset    First candidate index to show on this page.
 * @param shown_out Receives the number of candidates shown on this page.
 * @return Text starting and ending with a newline, for free().
 */
UNITY_STATIC char *complete_listing_page(const completion *c, size_t cols,
                                         size_t rows, size_t offset,
                                         size_t *shown_out) {
    size_t widest = 0;
    for (int i = 0; i < c->count; i++) {
        size_t w = shown_name(nullptr, candidate_base(c->list[i]));
        if (w > widest)
            widest = w;
    }
    size_t per_row = cols / (widest + 2);
    if (!per_row)
        per_row = 1;
    /* One screen: the rows left after the line being edited and the footer
     * line when paging or truncated. */
    size_t max_rows = rows > 2 ? rows - 2 : 1;
    size_t page_cap = per_row * max_rows;
    size_t total = (size_t)c->count;
    if (offset >= total)
        offset = 0;
    size_t rem = total - offset;
    size_t shown = rem > page_cap ? page_cap : rem;
    if (shown_out)
        *shown_out = shown;
    size_t nrows = shown ? (shown + per_row - 1) / per_row : 0;
    size_t cap = shown * (widest + 2) + nrows + 128;
    char *text = xmalloc(cap);
    size_t k = 0;
    text[k++] = '\n';
    for (size_t r = 0; r < nrows; r++) {
        for (size_t col = 0; col < per_row; col++) {
            size_t idx = offset + col * nrows + r;
            if (idx >= offset + shown)
                break;
            const char *base = candidate_base(c->list[idx]);
            size_t w = shown_name(text + k, base);
            k += w;
            bool has_next = col + 1 < per_row &&
                            offset + (col + 1) * nrows + r < offset + shown;
            if (has_next) {
                for (size_t pad = w; pad < widest + 2; pad++)
                    text[k++] = ' ';
            }
        }
        text[k++] = '\n';
    }
    const char *plus = c->truncated ? "+" : "";
    const char *narrow = c->truncated ? "; narrow prefix for all" : "";
    if (offset + shown < total) {
        k += (size_t)snprintf(text + k, cap - k,
                              "-- %zu-%zu of %zu%s (Tab for more%s) --\n",
                              offset + 1, offset + shown, total, plus, narrow);
    } else if (offset > 0) {
        k += (size_t)snprintf(text + k, cap - k,
                              "-- %zu-%zu of %zu%s (end; Tab to wrap%s) --\n",
                              offset + 1, offset + shown, total, plus, narrow);
    } else if (c->truncated) {
        k += (size_t)snprintf(
            text + k, cap - k,
            "-- %zu+ entries (catalog limit reached; narrow prefix for all) "
            "--\n",
            total);
    }
    text[k] = '\0';
    return text;
}
