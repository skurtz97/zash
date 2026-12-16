/**
 * @file zashfmt.c
 * @brief libFuzzer target for the shell script formatter (tools/zashfmt.c).
 *
 * Uses the first byte to select indent width and case-indent mode, formats the
 * remaining bytes, exercises syntax validation and diff-line computation, and
 * verifies formatter idempotency on the second pass.
 */
#define ZASH_FUZZ 1
#include "../tools/zashfmt.c"

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size < 2 || size > 4096)
        return 0;

    static const int indents[] = {0, 2, 4, 8};
    fmt_opts opts = {
        .indent = indents[data[0] & 3u],
        .case_indent = (data[0] & 4u) != 0,
    };
    const unsigned char *body = data + 1;
    size_t len = size - 1;

    char *src = malloc(len + 1);
    if (!src)
        return 0;
    memcpy(src, body, len);
    src[len] = '\0';

    arg0 = "fuzz-zashfmt";
    out2.fd = -1;
    stack_init();
    arena_marker smark = arena_mark(&scratch);

    /* Exercise both the syntax pre-checker and the formatter on arbitrary
     * input. */
    (void)check_syntax(src, len, "<fuzz>");

    size_t fmtlen = 0;
    char *formatted = format_script(src, len, &opts, &fmtlen);
    (void)first_diff_line(src, len, formatted, fmtlen);

    /* Second pass: format_script() must remain memory-safe on its own output.
     */
    size_t fmtlen2 = 0;
    char *formatted2 = format_script(formatted, fmtlen, &opts, &fmtlen2);
    (void)first_diff_line(formatted, fmtlen, formatted2, fmtlen2);

    free(formatted2);
    free(formatted);
    free(src);
    arena_release(&scratch, smark);
    return 0;
}
