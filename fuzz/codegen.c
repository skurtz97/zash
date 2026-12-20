/**
 * @file codegen.c
 * @brief libFuzzer target for the listing analyzer (tools/codegen.c).
 *
 * The input is up to six texts with a byte of value 1 between them: a
 * compiler listing, the same file's -S output, its optimisation record,
 * AMBLIST's map, a CEEDUMP and the results of bench.sh.  What they describe
 * then goes through the control-flow analysis and every report.
 */
#define ZASH_FUZZ 1
#include "../tools/codegen.c"

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    /* Static: what fail() jumps away from is freed on the next call. */
    static build b;
    if (keep == nullptr) {
        arg0 = "fuzz-codegen";
        stack_init();
        keep = arena_new();
        if (freopen("/dev/null", "w", stdout) == nullptr)
            abort();
    }
    unload(&b);
    b.dir = "/dev/null";
    memset(intern_table, 0, sizeof intern_table);
    arena_reset(keep);
    arena_marker mark = arena_mark(&scratch);

    char *part[6];
    char *s = arena_strndup(&scratch, (const char *)data, size);
    for (size_t i = 0; i < ARRAY_LEN(part); i++) {
        part[i] = s;
        s += strcspn(s, "\1");
        if (*s != '\0')
            *s++ = '\0';
    }
    if (setjmp(fuzz_failed) == 0) {
        read_listing(&b, intern("src/a.c"), part[0]);
        if (*part[1] != '\0')
            read_places(&b, 0, "src/a.c", part[1]);
        read_remarks(&b, part[2]);
        if (*part[3] != '\0')
            read_map(&b, "zash.map", part[3]);
        if (b.nf > 0) {
            cmd_top(&b, 5, "loops");
            cmd_diff(&b, &b, 5, nullptr);
            cmd_show(&b, b.f[0].name, true);
            diff_func(&b.f[0], &b.f[b.nf - 1]);
            if (b.nr > 0)
                cmd_opt(&b, 5, nullptr);
            if (*part[5] != '\0')
                cmd_bench(&b, &b, &b, part[5], 5, true);
            failure *d = zeroed(&scratch, 1, sizeof *d);
            read_dump(d, part[4]);
            report(&b, d);
        }
    }
    arena_release(&scratch, mark);
    return 0;
}