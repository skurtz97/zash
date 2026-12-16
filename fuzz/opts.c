/**
 * @file opts.c
 * @brief libFuzzer target for `set` / CLI option parsing in src/main.c
 *        (`parse_set_options`, `option_set_letter`, `option_set_name`,
 *        `option_is_set`, `options_print`, `option_letters`) under
 *        ASan/UBSan/LSan.
 */
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

int zash_main(int argc, char **argv);
#define main zash_main
#include "../src/main.c"
#undef main
#include "../src/expand.h"

/* Stubs this harness needs beyond the defaults in fuzz/stubs.c. */
shparam shellparam;

void input_push_string(const char *s, size_t len) {
    (void)s;
    (void)len;
}
node *parse_command(arena *a, bool *eof) {
    (void)a;
    if (eof)
        *eof = true;
    return nullptr;
}
void var_init(char **envp) {
    (void)envp;
}
void var_set(const char *name, const char *value, unsigned flags) {
    (void)name;
    (void)value;
    (void)flags;
}
void params_set(char **argv, int n) {
    (void)argv;
    (void)n;
}
void exec_init(void) {
}
int eval_node(node *n, unsigned flags) {
    (void)n;
    (void)flags;
    return 0;
}
void trap_init(void) {
}
void trap_run_exit(void) {
}
void trap_sig_default(int sig) {
    (void)sig;
}
void jc_exit(void) {
}
void pwd_init(void) {
}
void interact_init(void) {
}
void interact_exit(void) {
}
void hist_init(void) {
}
unsigned sys_init(void) {
    return 0;
}
bool sys_drop_caps(void) {
    return true;
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size < 2 || size > 512)
        return 0;

    unsigned mode = data[0] % 3u;
    size_t len = size - 1;
    char *buf = malloc(len + 1);
    if (!buf)
        return 0;
    memcpy(buf, data + 1, len);
    buf[len] = '\0';

    opt = (options){0};
    startup = (data[0] & 8u) != 0;
    out1 = (output){.fd = OUT_MEM};
    out2.fd = -1;
    stack_init();
    arena_marker smark = arena_mark(&scratch);

    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        if (mode == 0) {
            /* 1. Split input on NUL bytes into argv and parse as `set`. */
            char *argv[16];
            int argc = 0;
            argv[argc++] = "set";
            char *p = buf;
            char *end = buf + len;
            while (p <= end && argc < 15) {
                argv[argc++] = p;
                char *nul = memchr(p, '\0', (size_t)(end - p));
                if (!nul)
                    break;
                p = nul + 1;
            }
            argv[argc] = nullptr;
            bool set_params = false;
            (void)parse_set_options(argc, argv, &set_params);
            (void)option_letters();
        } else if (mode == 1) {
            /* 2. Direct option_set_name / option_is_set / options_print. */
            (void)option_set_name(buf, (data[0] & 16u) != 0);
            (void)option_is_set(buf);
            options_print((data[0] & 32u) != 0);
        } else {
            /* 3. Letter-by-letter option_set_letter + option_letters. */
            for (size_t i = 0; i < len; i++)
                (void)option_set_letter((unsigned char)buf[i], (i & 1u) == 0);
            (void)option_letters();
        }
    }
    exc_handler = prev;

    free(out1.buf);
    out1 = (output){.fd = -1};
    arena_release(&scratch, smark);
    free(buf);
    return 0;
}
