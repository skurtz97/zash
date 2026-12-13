/**
 * @file zashc.c
 * @brief zashc: Lua-style (luac) binary compiler for zash shell scripts.
 *
 * Parses a shell script with zash's own parser and emits a portable,
 * endian-independent `.zashc` binary IR (magic `\x1bZBC`, interned string
 * constant pool, and flat tagged AST records) that `zash` loads and executes
 * directly with zero lexing or parsing.
 *
 * Usage:
 *   zashc [-l] [-p] [-s] [-o out.zashc] [file | -]
 */
#include "parser.h"
#include "bytecode.h"

#include "exec.h"
#include "expand.h"
#include "interact.h"
#include "sys.h"
#include "var.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- minimal shell-core hooks for parser.c / input.c / util.c -------- */

options opt;
const char *arg0 = "zashc";
int cur_lineno;
redirsave *redir_top;
varscope *var_scope;

void arith_unwind(void) {
}
void redir_unwind(redirsave *to) {
    (void)to;
}
void scope_unwind(varscope *to) {
    (void)to;
}
void trap_poll(void) {
}
bool interact_read(input_src *in) {
    (void)in;
    return false;
}
const char *var_get(const char *name) {
    (void)name;
    return nullptr;
}
char *path_search(const char *name, const char *path, bool executable) {
    (void)name;
    (void)path;
    (void)executable;
    return nullptr;
}
[[noreturn]] void exit_shell(int status) {
    flush_all();
    exit(status);
}
#ifndef __MVS__
size_t sys_stack_size(void);
size_t sys_stack_size(void) {
    return 0;
}
#endif

/** @brief Write all @p len bytes to @p fd, retrying short writes and EINTR. */
[[nodiscard]] static bool write_all(int fd, const unsigned char *buf,
                                    size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, buf + off, len - off);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        off += (size_t)n;
    }
    return true;
}

/** @brief Derive default output path (`foo.sh` -> `foo.zashc`, `-` ->
 * `zashc.out`). */
[[nodiscard]] static char *default_out_path(const char *inpath) {
    if (!inpath || !strcmp(inpath, "-"))
        return xstrdup("zashc.out");
    size_t len = strlen(inpath);
    size_t base = len;
    if (len > 3 && !strcmp(inpath + len - 3, ".sh"))
        base = len - 3;
    static const char ext[] = ".zashc";
    char *out = xmalloc(base + sizeof ext);
    memcpy(out, inpath, base);
    memcpy(out + base, ext, sizeof ext);
    return out;
}

static void usage(void) {
    out_printf(&out2, "usage: zashc [-l] [-p] [-s] [-o output] [file | -]\n");
    out_flush(&out2);
}

int main(int argc, char **argv) {
    stack_init();

    bool list_ir = false;
    bool parse_only = false;
    unsigned flags = 0;
    const char *out_path = nullptr;

    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        if (!strcmp(argv[i], "-o")) {
            if (++i >= argc) {
                usage();
                return 2;
            }
            out_path = argv[i];
            continue;
        }
        for (const char *p = argv[i] + 1; *p; p++) {
            switch (*p) {
            case 'l':
                list_ir = true;
                break;
            case 'p':
                parse_only = true;
                break;
            case 's':
                flags |= ZBC_STRIP;
                break;
            default:
                usage();
                return 2;
            }
        }
    }

    if (argc - i > 1) {
        usage();
        return 2;
    }
    const char *in_path = i < argc ? argv[i] : "-";
    bool is_stdin = !strcmp(in_path, "-");
    int fd = is_stdin ? STDIN_FILENO : open(in_path, O_RDONLY);
    if (fd < 0) {
        out_printf(&out2, "zashc: %s: %s\n", in_path, strerror(errno));
        out_flush(&out2);
        return 2;
    }

    /* Check if input is already a compiled `.zashc` binary (e.g. `zashc -l
     * foo.zashc`). */
    unsigned char magic[4] = {0};
    bool is_zbc = false;
    if (!is_stdin) {
        ssize_t n = read(fd, magic, sizeof magic);
        if (n == 4 && zbc_is_magic(magic, 4))
            is_zbc = true;
        if (lseek(fd, 0, SEEK_SET) < 0) {
            out_printf(&out2, "zashc: %s: %s\n", in_path, strerror(errno));
            out_flush(&out2);
            close(fd);
            return 2;
        }
    }

    arena *pa = arena_new();
    node **cmds = nullptr;
    size_t ncmds = 0;

    if (is_zbc) {
        size_t flen = 0;
        unsigned char *raw = zbc_read_fd(fd, &flen);
        close(fd);
        if (!raw || !zbc_decode(raw, flen, pa, &cmds, &ncmds)) {
            free(raw);
            arena_unref(pa);
            out_printf(&out2, "zashc: %s: invalid .zashc file\n", in_path);
            out_flush(&out2);
            return 2;
        }
        free(raw);
    } else {
#ifdef __MVS__
        /* Only a file zashc opened: stdin's conversion state belongs to
         * the caller and every program sharing it (STANDARDS 5.2). */
        if (!is_stdin)
            sys_input_cvt(fd);
#endif
        arg0 = is_stdin ? "(standard input)" : in_path;
        cur_lineno = 1;
        parser_reset();

        node **volatile vcmds = nullptr;
        volatile size_t vncmds = 0;
        volatile size_t vcap = 0;
        volatile bool ok = true;
        jmploc jl;
        exc_catch(&jl);
        if (setjmp(jl.buf) != 0) {
            ok = false;
        } else {
            input_push_fd(fd, is_stdin);
            for (bool eof = false; !eof;) {
                node *n = parse_command(pa, &eof);
                if (n) {
                    if (vncmds == vcap) {
                        size_t ncap = vcap ? vcap * 2 : 32;
                        vcmds = xrealloc(vcmds, ncap * sizeof *vcmds);
                        vcap = ncap;
                    }
                    vcmds[vncmds++] = n;
                }
            }
            input_pop();
        }
        exc_handler = nullptr;
        if (!is_stdin)
            close(fd);
        if (!ok) {
            free(vcmds);
            arena_unref(pa);
            return 2;
        }
        cmds = vcmds;
        ncmds = vncmds;
    }

    if (list_ir)
        zbc_disasm(cmds, ncmds);

    int rc = 0;
    if (!parse_only && !(is_zbc && list_ir && !out_path)) {
        size_t blen = 0;
        unsigned char *img = zbc_encode(cmds, ncmds, flags, &blen);
        if (!img) {
            out_printf(&out2, "zashc: %s: failed to encode IR\n", in_path);
            out_flush(&out2);
            rc = 2;
        } else {
            char *owned_out = nullptr;
            const char *dest = out_path;
            if (!dest) {
                owned_out = default_out_path(in_path);
                dest = owned_out;
            }
            int ofd = open(dest, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (ofd < 0) {
                out_printf(&out2, "zashc: %s: %s\n", dest, strerror(errno));
                out_flush(&out2);
                rc = 2;
            } else {
                if (!write_all(ofd, img, blen) || close(ofd) < 0) {
                    out_printf(&out2, "zashc: %s: %s\n", dest, strerror(errno));
                    out_flush(&out2);
                    rc = 2;
                }
            }
            free(owned_out);
            free(img);
        }
    }

    if (is_zbc)
        zbc_free_funcs(cmds, ncmds);
    else
        free(cmds);
    arena_unref(pa);
    flush_all();
    return rc;
}
