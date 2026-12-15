/**
 * @file zashcheck.c
 * @brief libFuzzer target for the portability & lint checker
 *        (tools/zashcheck.c).
 *
 * Parses arbitrary scripts into an AST and runs all check passes (POSIX, IBM
 * z/OS sh, and ShellCheck-style lint) under ASan/UBSan.
 */
#define ZASH_FUZZ 1
#include "../tools/zashcheck.c"

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size == 0 || size > 4096)
        return 0;

    char *src = malloc(size + 1);
    if (!src)
        return 0;
    memcpy(src, data, size);
    src[size] = '\0';

    arg0 = "fuzz-zashcheck";
    out1 = (output){.fd = OUT_MEM};
    out2.fd = -1;
    targets = LACKS_BOTH | LACKS_LINT;
    stack_init();
    clear_findings();
    nfuncs = 0;
    subshell_depth = 0;
    walk_func_depth = 0;
    walk_loop_depth = 0;
    walk_read_depth = 0;
    status_checked = false;
    nfor_vars = 0;

    arena *pa = arena_new();
    arena_marker smark = arena_mark(&scratch);
    node **volatile vcmds = nullptr;
    volatile size_t vncmds = 0;

    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        input_push_string(src, size);
        for (bool eof = false; !eof;) {
            node *n = parse_command(pa, &eof);
            if (n) {
                vcmds = xrealloc(vcmds, (vncmds + 1) * sizeof *vcmds);
                vcmds[vncmds++] = n;
            }
        }
        input_pop();
    }
    exc_handler = prev;

    node **cmds = vcmds;
    size_t ncmds = vncmds;
    for (size_t i = 0; i < ncmds; i++)
        collect_funcs(cmds[i]);
    for (size_t i = 0; i < ncmds; i++)
        walk(cmds[i]);
    print_findings("<fuzz>");

    clear_findings();
    free(found);
    found = nullptr;
    capfound = 0;
    free(funcs);
    funcs = nullptr;
    nfuncs = 0;
    free(cmds);
    free(out1.buf);
    out1 = (output){.fd = -1};
    arena_release(&scratch, smark);
    arena_unref(pa);
    free(src);
    return 0;
}
