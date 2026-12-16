/**
 * @file complete.c
 * @brief libFuzzer target for Tab completion escaping, column listing, and
 *        line/prefix analysis (src/complete.c).
 */
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#include "../src/ast.h"
#include "../src/exec.h"
#include "../src/expand.h"
#include "../src/interact.h"
#include "../src/parser.h"
#include "../src/shell.h"
#include "../src/sys.h"
#include "../src/var.h"

/* Stubs this harness needs beyond the defaults in fuzz/stubs.c. */
const builtin builtins[] = {
    {"echo", nullptr, 0},
    {"printf", nullptr, 0},
    {"test", nullptr, 0},
};
const size_t nbuiltins = ARRAY_LEN(builtins);

bool is_exec_file(const char *path) {
    (void)path;
    return false;
}
void func_each(void (*fn)(const char *name, void *arg), void *arg) {
    fn("myfunc", arg);
}
bool sys_has_catalog(void) {
    return true;
}
bool sys_catalog_list(const char *filter, mvs_name_fn *fn, void *arg,
                      bool *truncated) {
    (void)filter;
    fn("SYS1.MACLIB", 'A', arg);
    fn("SYS1.PARMLIB", 'A', arg);
    if (truncated)
        *truncated = false;
    return true;
}
bool sys_pds_members(const char *dsn, mvs_name_fn *fn, void *arg) {
    (void)dsn;
    fn("IEASYS00", 0, arg);
    fn("PROG00", 0, arg);
    return true;
}
bool sys_dd_names(mvs_name_fn *fn, void *arg) {
    fn("SYSPRINT", 0, arg);
    fn("SYSIN", 0, arg);
    return true;
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    static bool initialized;
    if (!initialized) {
        initialized = true;
        out2.fd = -1;
        stack_init();
        var_set("PATH", "", 0);
        var_set("HOME", "/nonexistent", 0);
        var_set("FOO", "bar", 0);
        var_set("ZOS_SYSNAME", "SYS1", 0);
        alias_set("ll", "ls -l");
    }
    if (size < 3 || size > 1024)
        return 0;

    unsigned mode = data[0] % 3u;
    arena_marker smark = arena_mark(&scratch);

    if (mode == 0) {
        /* 1. Candidate escaping (quoted and unquoted). */
        size_t len = size - 1;
        char *s = malloc(len + 1);
        if (!s)
            return 0;
        memcpy(s, data + 1, len);
        s[len] = '\0';
        char *e1 = complete_escaped(s, len, false);
        char *e2 = complete_escaped(s, len, true);
        free(e1);
        free(e2);
        free(s);
    } else if (mode == 1) {
        /* 2. Multi-column paged listing layout. */
        size_t cols = data[1];
        size_t rows = data[2] & 31u;
        size_t len = size - 3;
        char *buf = malloc(len + 1);
        if (!buf)
            return 0;
        memcpy(buf, data + 3, len);
        buf[len] = '\0';

        char *items[32];
        int count = 0;
        char *p = buf;
        char *end = buf + len;
        while (p <= end && count < 32) {
            items[count++] = p;
            char *nul = memchr(p, '\0', (size_t)(end - p));
            if (!nul)
                break;
            p = nul + 1;
        }
        completion c = {
            .list = items,
            .count = count,
            .truncated = (data[0] & 8u) != 0,
        };
        size_t shown = 0;
        char *page1 = complete_listing_page(&c, cols, rows, 0, &shown);
        char *page2 = complete_listing_page(&c, cols, rows, shown, nullptr);
        free(page1);
        free(page2);
        free(buf);
    } else {
        /* 3. Line word/quote/MVS/variable completion (no PATH scan). */
        size_t len = size - 2;
        char *line = malloc(len + 1);
        if (!line)
            return 0;
        for (size_t i = 0; i < len; i++)
            line[i] = data[2 + i] ? (char)data[2 + i] : ' ';
        line[len] = '\0';
        size_t cursor = len ? (size_t)data[1] % (len + 1) : 0;
        completion c = {0};
        complete_line(line, cursor, &c);
        complete_free(&c);
        free(line);
    }

    arena_release(&scratch, smark);
    return 0;
}
