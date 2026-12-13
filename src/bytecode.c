/**
 * @file bytecode.c
 * @brief Binary IR (.zashc) encoder, decoder, and disassembler.
 *
 * Wire format (all integers explicit little-endian for x86-64 <-> s390x
 * portability):
 *   [0..3]   magic: 0x1b 'Z' 'B' 'C'
 *   [4]      version (1)
 *   [5]      reserved (0)
 *   [6..7]   flags (0)
 *   [8..11]  ncmds (u32)
 *   [12..15] strtab_len (u32)
 *   [16 .. 16+strtab_len-1]  string pool (NUL-terminated strings)
 *   [16+strtab_len .. EOF]   tagged AST stream
 */
#include "bytecode.h"
#include "sys.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static constexpr int ZBC_MAX_DEPTH = 256;
static constexpr uint32_t ZBC_STR_NONE = UINT32_MAX;
static constexpr uint32_t ZBC_MAX_COUNT = 1u << 20;
static constexpr size_t ZBC_FILE_MAX = (size_t)16 << 20;

/* ---- dynamic byte buffer for encoding -------------------------------- */

typedef struct zbuf {
    unsigned char *data;
    size_t len;
    size_t cap;
} zbuf;

static void zb_reserve(zbuf *b, size_t extra) {
    size_t need = 0;
    if (zash_ckd_add(&need, b->len, extra)) {
        out_printf(&out2, "zashc: output too large\n");
        exit_shell(2);
    }
    if (b->data && need <= b->cap)
        return;
    size_t ncap = b->cap ? b->cap : 256;
    while (ncap < need) {
        if (zash_ckd_mul(&ncap, ncap, (size_t)2)) {
            ncap = need;
            break;
        }
    }
    b->data = xrealloc(b->data, ncap);
    b->cap = ncap;
}

static inline void zb_u8(zbuf *b, uint8_t v) {
    if (!b->data || b->cap - b->len < 1)
        zb_reserve(b, 1);
    b->data[b->len++] = v;
}

static inline void zb_u16(zbuf *b, uint16_t v) {
    if (!b->data || b->cap - b->len < 2)
        zb_reserve(b, 2);
    unsigned char *p = b->data + b->len;
    p[0] = (unsigned char)(v & 0xffu);
    p[1] = (unsigned char)((v >> 8) & 0xffu);
    b->len += 2;
}

static inline void zb_u32(zbuf *b, uint32_t v) {
    if (!b->data || b->cap - b->len < 4)
        zb_reserve(b, 4);
    unsigned char *p = b->data + b->len;
    p[0] = (unsigned char)(v & 0xffu);
    p[1] = (unsigned char)((v >> 8) & 0xffu);
    p[2] = (unsigned char)((v >> 16) & 0xffu);
    p[3] = (unsigned char)((v >> 24) & 0xffu);
    b->len += 4;
}

static void zb_bytes(zbuf *b, const void *src, size_t n) {
    if (!n)
        return;
    zb_reserve(b, n);
    memcpy(b->data + b->len, src, n);
    b->len += n;
}

/* ---- encoder (with hash-interned string constant pool) --------------- */

typedef struct str_slot {
    uint32_t off;
    uint32_t len;
    uint32_t hash;
    bool used;
} str_slot;

typedef struct zenc {
    zbuf strs;
    zbuf body;
    str_slot *tab;
    size_t tab_cap;
    size_t tab_used;
    unsigned flags;
    bool failed;
} zenc;

static uint32_t hash_bytes(const char *s, size_t len) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= (unsigned char)s[i];
        h *= 16777619u;
    }
    return h;
}

static void strtab_grow(zenc *e) {
    size_t ncap = e->tab_cap ? e->tab_cap * 2 : 128;
    str_slot *ntab = xmalloc(ncap * sizeof *ntab);
    memset(ntab, 0, ncap * sizeof *ntab);
    size_t mask = ncap - 1;
    for (size_t i = 0; i < e->tab_cap; i++) {
        if (!e->tab[i].used)
            continue;
        size_t idx = e->tab[i].hash & mask;
        while (ntab[idx].used)
            idx = (idx + 1) & mask;
        ntab[idx] = e->tab[i];
    }
    free(e->tab);
    e->tab = ntab;
    e->tab_cap = ncap;
}

static uint32_t enc_str_n(zenc *e, const char *s, size_t len) {
    if (!s)
        return ZBC_STR_NONE;
    if (e->strs.len > UINT32_MAX - 1 || len > UINT32_MAX - 1) {
        e->failed = true;
        return ZBC_STR_NONE;
    }
    if (e->tab_used * 2 >= e->tab_cap)
        strtab_grow(e);
    uint32_t h = hash_bytes(s, len);
    size_t mask = e->tab_cap - 1;
    size_t idx = h & mask;
    while (e->tab[idx].used) {
        if (e->tab[idx].hash == h && e->tab[idx].len == len && e->strs.data &&
            memcmp(e->strs.data + e->tab[idx].off, s, len) == 0)
            return e->tab[idx].off;
        idx = (idx + 1) & mask;
    }
    uint32_t off = (uint32_t)e->strs.len;
    zb_bytes(&e->strs, s, len);
    zb_u8(&e->strs, 0);
    e->tab[idx] =
        (str_slot){.off = off, .len = (uint32_t)len, .hash = h, .used = true};
    e->tab_used++;
    return off;
}

static void enc_cstr(zenc *e, const char *s) {
    if (!s) {
        zb_u32(&e->body, ZBC_STR_NONE);
        return;
    }
    size_t len = strlen(s);
    uint32_t off = enc_str_n(e, s, len);
    zb_u32(&e->body, off);
    zb_u32(&e->body, (uint32_t)len);
}

static void enc_node(zenc *e, const node *n, int depth);
static void enc_parts(zenc *e, const wpart *p, int depth);

static void enc_word(zenc *e, const word *w, int depth) {
    if (!w) {
        zb_u8(&e->body, 0);
        return;
    }
    zb_u8(&e->body, 1);
    enc_cstr(e, w->plain);
    zb_u32(&e->body, (uint32_t)w->assign_len);
    enc_parts(e, w->parts, depth + 1);
}

static void enc_words(zenc *e, const word *w, int depth) {
    uint32_t count = 0;
    for (const word *t = w; t; t = t->next)
        count++;
    zb_u32(&e->body, count);
    for (; w; w = w->next)
        enc_word(e, w, depth);
}

static void enc_parts(zenc *e, const wpart *p, int depth) {
    if (depth > ZBC_MAX_DEPTH) {
        e->failed = true;
        return;
    }
    uint32_t count = 0;
    for (const wpart *t = p; t; t = t->next)
        count++;
    zb_u32(&e->body, count);
    for (; p; p = p->next) {
        zb_u8(&e->body, (uint8_t)p->kind);
        zb_u8(&e->body, p->quoted ? 1 : 0);
        switch (p->kind) {
        case P_LIT: {
            uint32_t off = enc_str_n(e, p->u.lit.s, p->u.lit.len);
            zb_u32(&e->body, off);
            zb_u32(&e->body, (uint32_t)p->u.lit.len);
            break;
        }
        case P_PARAM: {
            const param *pm = p->u.param;
            uint32_t off = enc_str_n(e, pm->name, pm->nlen);
            zb_u32(&e->body, off);
            zb_u32(&e->body, (uint32_t)pm->nlen);
            zb_u8(&e->body, (uint8_t)pm->type);
            zb_u8(&e->body, (uint8_t)pm->op);
            zb_u8(&e->body, pm->colon ? 1 : 0);
            zb_u8(&e->body, (uint8_t)pm->special);
            zb_u32(&e->body, (uint32_t)pm->pos);
            enc_parts(e, pm->arg, depth + 1);
            break;
        }
        case P_CMDSUB:
            enc_node(e, p->u.cmd, depth + 1);
            break;
        case P_ARITH:
            enc_parts(e, p->u.arith, depth + 1);
            break;
        }
    }
}

static void enc_redirs(zenc *e, const redir *r, int depth) {
    uint32_t count = 0;
    for (const redir *t = r; t; t = t->next)
        count++;
    zb_u32(&e->body, count);
    for (; r; r = r->next) {
        zb_u32(&e->body, (uint32_t)r->fd);
        zb_u8(&e->body, (uint8_t)r->op);
        enc_word(e, r->target, depth + 1);
    }
}

static void enc_cond(zenc *e, const cond *c, int depth) {
    if (!c) {
        zb_u8(&e->body, 0);
        return;
    }
    if (depth > ZBC_MAX_DEPTH) {
        e->failed = true;
        return;
    }
    zb_u8(&e->body, 1);
    zb_u8(&e->body, (uint8_t)c->kind);
    zb_u8(&e->body, (uint8_t)c->op);
    zb_u8(&e->body, (uint8_t)c->uop);
    enc_cond(e, c->left, depth + 1);
    enc_cond(e, c->right, depth + 1);
    enc_word(e, c->a, depth + 1);
    enc_word(e, c->b, depth + 1);
}

static void enc_node(zenc *e, const node *n, int depth) {
    if (!n) {
        zb_u8(&e->body, 0);
        return;
    }
    if (depth > ZBC_MAX_DEPTH) {
        e->failed = true;
        return;
    }
    zb_u8(&e->body, 1);
    zb_u8(&e->body, (uint8_t)n->kind);
    zb_u32(&e->body, (e->flags & ZBC_STRIP) ? 0u : (uint32_t)n->lineno);
    enc_redirs(e, n->redirs, depth + 1);
    switch (n->kind) {
    case N_SIMPLE:
        enc_words(e, n->u.simple.assigns, depth + 1);
        enc_words(e, n->u.simple.args, depth + 1);
        break;
    case N_PIPE:
        zb_u32(&e->body, (uint32_t)n->u.pipe.n);
        for (int i = 0; i < n->u.pipe.n; i++)
            enc_node(e, n->u.pipe.cmds[i], depth + 1);
        break;
    case N_AND:
    case N_OR:
    case N_SEQ:
        enc_node(e, n->u.bin.left, depth + 1);
        enc_node(e, n->u.bin.right, depth + 1);
        break;
    case N_NOT:
    case N_BG:
    case N_SUBSHELL:
    case N_GROUP:
        enc_node(e, n->u.body, depth + 1);
        break;
    case N_TIME:
        zb_u8(&e->body, n->u.time.posix ? 1 : 0);
        enc_node(e, n->u.time.body, depth + 1);
        break;
    case N_ARITH:
        enc_parts(e, n->u.arith, depth + 1);
        break;
    case N_COND:
        enc_cond(e, n->u.cond, depth + 1);
        break;
    case N_IF:
        enc_node(e, n->u.if_.cond, depth + 1);
        enc_node(e, n->u.if_.then_part, depth + 1);
        enc_node(e, n->u.if_.else_part, depth + 1);
        break;
    case N_WHILE:
    case N_UNTIL:
        enc_node(e, n->u.loop.cond, depth + 1);
        enc_node(e, n->u.loop.body, depth + 1);
        break;
    case N_FOR:
        enc_cstr(e, n->u.for_.var);
        zb_u8(&e->body, n->u.for_.has_in ? 1 : 0);
        zb_u8(&e->body, n->u.for_.menu ? 1 : 0);
        enc_words(e, n->u.for_.words, depth + 1);
        enc_node(e, n->u.for_.body, depth + 1);
        break;
    case N_CASE: {
        enc_word(e, n->u.case_.subject, depth + 1);
        uint32_t count = 0;
        for (const caseitem *ci = n->u.case_.items; ci; ci = ci->next)
            count++;
        zb_u32(&e->body, count);
        for (const caseitem *ci = n->u.case_.items; ci; ci = ci->next) {
            zb_u8(&e->body, ci->fallthrough ? 1 : 0);
            enc_words(e, ci->patterns, depth + 1);
            enc_node(e, ci->body, depth + 1);
        }
        break;
    }
    case N_FUNC:
        enc_cstr(e, n->u.func.name);
        zb_u8(&e->body, n->u.func.ksh ? 1 : 0);
        enc_node(e, n->u.func.body, depth + 1);
        break;
    }
}

[[nodiscard]] unsigned char *zbc_encode(node *const *cmds, size_t ncmds,
                                        unsigned flags, size_t *out_len) {
    if (ncmds > ZBC_MAX_COUNT)
        return nullptr;
    zenc e = {.flags = flags};
    for (size_t i = 0; i < ncmds; i++)
        enc_node(&e, cmds[i], 0);
    free(e.tab);
    if (e.failed || e.strs.len > UINT32_MAX) {
        free(e.strs.data);
        free(e.body.data);
        return nullptr;
    }

    zbuf out = {0};
    zb_bytes(&out, ZBC_MAGIC, sizeof ZBC_MAGIC);
    zb_u8(&out, ZBC_VERSION);
    zb_u8(&out, 0);
    zb_u16(&out, (uint16_t)(flags & 0xffffu));
    zb_u32(&out, (uint32_t)ncmds);
    zb_u32(&out, (uint32_t)e.strs.len);
    zb_bytes(&out, e.strs.data, e.strs.len);
    zb_bytes(&out, e.body.data, e.body.len);
    free(e.strs.data);
    free(e.body.data);
    *out_len = out.len;
    return out.data;
}

[[nodiscard]] unsigned char *zbc_read_fd(int fd, size_t *out_len) {
    struct stat st;
    size_t cap = 4096;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
        if ((size_t)st.st_size > ZBC_FILE_MAX) {
            errno = EFBIG;
            return nullptr;
        }
        cap = (size_t)st.st_size + 1;
    }
    size_t len = 0;
    unsigned char *buf = xmalloc(cap);
    for (;;) {
        if (len == cap) {
            if (cap >= ZBC_FILE_MAX) {
                free(buf);
                errno = EFBIG;
                return nullptr;
            }
            size_t ncap = cap * 2;
            if (ncap > ZBC_FILE_MAX)
                ncap = ZBC_FILE_MAX;
            buf = xrealloc(buf, ncap);
            cap = ncap;
        }
        ssize_t n = read(fd, buf + len, cap - len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            free(buf);
            return nullptr;
        }
        if (n == 0)
            break;
        len += (size_t)n;
    }
    *out_len = len;
    return buf;
}

/* ---- decoder --------------------------------------------------------- */

typedef struct zdec {
    const unsigned char *buf;
    size_t len;
    size_t pos;
    arena *root_arena;
    const char *strtab;
    size_t strtab_len;
    arena **funcs; /* every N_FUNC arena made, released if decoding fails */
    size_t nfuncs;
    bool err;
} zdec;

static uint8_t dec_u8(zdec *d) {
    if (d->err || d->pos >= d->len) {
        d->err = true;
        return 0;
    }
    return d->buf[d->pos++];
}

static uint16_t dec_u16(zdec *d) {
    if (d->err || d->len - d->pos < 2) {
        d->err = true;
        return 0;
    }
    uint16_t v = (uint16_t)((uint16_t)d->buf[d->pos] |
                            ((uint16_t)d->buf[d->pos + 1] << 8));
    d->pos += 2;
    return v;
}

static uint32_t dec_u32(zdec *d) {
    if (d->err || d->len - d->pos < 4) {
        d->err = true;
        return 0;
    }
    uint32_t v = (uint32_t)d->buf[d->pos] |
                 ((uint32_t)d->buf[d->pos + 1] << 8) |
                 ((uint32_t)d->buf[d->pos + 2] << 16) |
                 ((uint32_t)d->buf[d->pos + 3] << 24);
    d->pos += 4;
    return v;
}

static const char *dec_str_n(zdec *d, arena *a, size_t *len_out) {
    uint32_t off = dec_u32(d);
    uint32_t slen = dec_u32(d);
    if (d->err)
        return nullptr;
    if (off == ZBC_STR_NONE) {
        if (len_out)
            *len_out = 0;
        return nullptr;
    }
    size_t end = 0;
    if (zash_ckd_add(&end, (size_t)off, (size_t)slen) || end >= d->strtab_len ||
        d->strtab[end] != '\0') {
        d->err = true;
        return nullptr;
    }
    if (len_out)
        *len_out = slen;
    /* Zero-copy into the bulk-loaded string pool for root-arena strings;
     * N_FUNC bodies own a separate arena that outlives the top-level script. */
    if (a == d->root_arena)
        return d->strtab + off;
    return arena_strndup(a, d->strtab + off, slen);
}

static const char *dec_cstr(zdec *d, arena *a) {
    uint32_t off = dec_u32(d);
    if (d->err || off == ZBC_STR_NONE)
        return nullptr;
    uint32_t slen = dec_u32(d);
    size_t end = 0;
    if (d->err || zash_ckd_add(&end, (size_t)off, (size_t)slen) ||
        end >= d->strtab_len || d->strtab[end] != '\0') {
        d->err = true;
        return nullptr;
    }
    return arena_strndup(a, d->strtab + off, slen);
}

static node *dec_node(zdec *d, arena *a, int depth);
static wpart *dec_parts(zdec *d, arena *a, int depth);

/**
 * @brief Whether a decoded word's `assign_len` is one the parser could have
 *        set: the length of a NAME in an unquoted literal first part that
 *        is followed by `=`.
 *
 * expand_assign() and the PATH check in exec.c index the first part with
 * it, so a value from a crafted file must not reach them unchecked.
 */
static bool assign_ok(const word *w) {
    const wpart *p = w->parts;
    return p && p->kind == P_LIT && !p->quoted &&
           w->assign_len < p->u.lit.len &&
           name_len(p->u.lit.s) == w->assign_len &&
           p->u.lit.s[w->assign_len] == '=';
}

static word *dec_word(zdec *d, arena *a, int depth) {
    if (!dec_u8(d) || d->err)
        return nullptr;
    word *w = arena_alloc(a, sizeof *w);
    *w = (word){0};
    w->plain = dec_cstr(d, a);
    w->assign_len = dec_u32(d);
    w->parts = dec_parts(d, a, depth + 1);
    /* The parser sets `plain` from the first part, and node_text() and
     * cond.c read that part when `plain` is set.  (An empty here-document
     * body is a word with no parts at all.) */
    if (!d->err &&
        ((w->plain && !w->parts) || (w->assign_len && !assign_ok(w)))) {
        d->err = true;
        return nullptr;
    }
    return w;
}

static word *dec_words(zdec *d, arena *a, int depth) {
    uint32_t count = dec_u32(d);
    if (d->err || count > ZBC_MAX_COUNT) {
        d->err = true;
        return nullptr;
    }
    word *head = nullptr;
    word **tail = &head;
    for (uint32_t i = 0; i < count && !d->err; i++) {
        word *w = dec_word(d, a, depth);
        if (!w) {
            d->err = true;
            return nullptr;
        }
        *tail = w;
        tail = &w->next;
    }
    return head;
}

static wpart *dec_parts(zdec *d, arena *a, int depth) {
    if (depth > ZBC_MAX_DEPTH) {
        d->err = true;
        return nullptr;
    }
    uint32_t count = dec_u32(d);
    if (d->err || count > ZBC_MAX_COUNT) {
        d->err = true;
        return nullptr;
    }
    wpart *head = nullptr;
    wpart **tail = &head;
    for (uint32_t i = 0; i < count && !d->err; i++) {
        wpart *p = arena_alloc(a, sizeof *p);
        *p = (wpart){0};
        uint8_t kind = dec_u8(d);
        if (kind > P_ARITH) {
            d->err = true;
            return nullptr;
        }
        p->kind = (part_kind)kind;
        p->quoted = dec_u8(d) != 0;
        switch (p->kind) {
        case P_LIT:
            p->u.lit.s = dec_str_n(d, a, &p->u.lit.len);
            if (!p->u.lit.s)
                p->u.lit.s = "";
            break;
        case P_PARAM: {
            param *pm = arena_alloc(a, sizeof *pm);
            *pm = (param){0};
            pm->name = dec_str_n(d, a, &pm->nlen);
            uint8_t pt = dec_u8(d);
            uint8_t po = dec_u8(d);
            if (pt > PT_SPECIAL || po > PS_TRIMRR) {
                d->err = true;
                return nullptr;
            }
            pm->type = (param_type)pt;
            pm->op = (param_op)po;
            pm->colon = dec_u8(d) != 0;
            pm->special = (char)dec_u8(d);
            pm->pos = (int)dec_u32(d);
            pm->arg = dec_parts(d, a, depth + 1);
            /* What expand.c dereferences without checking, per type. */
            bool ok;
            switch (pm->type) {
            case PT_VAR:
                ok = pm->name && pm->nlen;
                break;
            case PT_SPECIAL:
                ok = pm->special && strchr("@*#?-$!", pm->special);
                break;
            default:
                ok = pm->pos >= 0;
                break;
            }
            if (!ok) {
                d->err = true;
                return nullptr;
            }
            p->u.param = pm;
            break;
        }
        case P_CMDSUB:
            p->u.cmd = dec_node(d, a, depth + 1);
            break;
        case P_ARITH:
            p->u.arith = dec_parts(d, a, depth + 1);
            break;
        }
        *tail = p;
        tail = &p->next;
    }
    return head;
}

static redir *dec_redirs(zdec *d, arena *a, int depth) {
    uint32_t count = dec_u32(d);
    if (d->err || count > ZBC_MAX_COUNT) {
        d->err = true;
        return nullptr;
    }
    redir *head = nullptr;
    redir **tail = &head;
    for (uint32_t i = 0; i < count && !d->err; i++) {
        redir *r = arena_alloc(a, sizeof *r);
        *r = (redir){0};
        r->fd = (int)dec_u32(d);
        uint8_t op = dec_u8(d);
        if (op > R_HERE) {
            d->err = true;
            return nullptr;
        }
        r->op = (redir_op)op;
        r->target = dec_word(d, a, depth + 1);
        /* The parser reads one digit; redir.c indexes fdplan.map[SYS_NFD]
         * and shifts a mask by the descriptor. */
        if (d->err || r->fd < 0 || r->fd >= SYS_NFD || !r->target) {
            d->err = true;
            return nullptr;
        }
        *tail = r;
        tail = &r->next;
    }
    return head;
}

static cond *dec_cond(zdec *d, arena *a, int depth) {
    if (!dec_u8(d) || d->err)
        return nullptr;
    if (depth > ZBC_MAX_DEPTH) {
        d->err = true;
        return nullptr;
    }
    cond *c = arena_alloc(a, sizeof *c);
    *c = (cond){0};
    uint8_t kind = dec_u8(d);
    uint8_t op = dec_u8(d);
    if (kind > CN_STRING || op > CO_SAMEFILE) {
        d->err = true;
        return nullptr;
    }
    c->kind = (cond_kind)kind;
    c->op = (cond_op)op;
    c->uop = (char)dec_u8(d);
    c->left = dec_cond(d, a, depth + 1);
    c->right = dec_cond(d, a, depth + 1);
    c->a = dec_word(d, a, depth + 1);
    c->b = dec_word(d, a, depth + 1);
    /* eval_cond() follows the operands its kind names without checking. */
    bool ok;
    switch (c->kind) {
    case CN_AND:
    case CN_OR:
        ok = c->left && c->right;
        break;
    case CN_NOT:
        ok = c->left != nullptr;
        break;
    case CN_BINARY:
        ok = c->a && c->b;
        break;
    default:
        ok = c->a != nullptr;
        break;
    }
    if (d->err || !ok) {
        d->err = true;
        return nullptr;
    }
    return c;
}

static node *dec_node(zdec *d, arena *a, int depth) {
    if (!dec_u8(d) || d->err)
        return nullptr;
    if (depth > ZBC_MAX_DEPTH) {
        d->err = true;
        return nullptr;
    }
    uint8_t kind = dec_u8(d);
    if (kind > N_TIME) {
        d->err = true;
        return nullptr;
    }
    node *n = arena_alloc(a, sizeof *n);
    *n = (node){0};
    n->kind = (node_kind)kind;
    n->lineno = (int)dec_u32(d);
    n->redirs = dec_redirs(d, a, depth + 1);
    switch (n->kind) {
    case N_SIMPLE:
        n->u.simple.assigns = dec_words(d, a, depth + 1);
        n->u.simple.args = dec_words(d, a, depth + 1);
        for (const word *w = n->u.simple.assigns; w; w = w->next) {
            if (!w->assign_len)
                d->err = true;
        }
        break;
    case N_PIPE: {
        uint32_t count = dec_u32(d);
        if (d->err || count == 0 || count > ZBC_MAX_COUNT) {
            d->err = true;
            return nullptr;
        }
        size_t bytes = 0;
        if (zash_ckd_mul(&bytes, (size_t)count, sizeof *n->u.pipe.cmds)) {
            d->err = true;
            return nullptr;
        }
        n->u.pipe.cmds = arena_alloc(a, bytes);
        n->u.pipe.n = (int)count;
        for (uint32_t i = 0; i < count && !d->err; i++) {
            n->u.pipe.cmds[i] = dec_node(d, a, depth + 1);
            if (!n->u.pipe.cmds[i])
                d->err = true;
        }
        break;
    }
    case N_AND:
    case N_OR:
    case N_SEQ:
        /* The parser never leaves a side empty; node_text() relies on it. */
        n->u.bin.left = dec_node(d, a, depth + 1);
        n->u.bin.right = dec_node(d, a, depth + 1);
        if (!n->u.bin.left || !n->u.bin.right)
            d->err = true;
        break;
    case N_NOT:
    case N_BG:
        n->u.body = dec_node(d, a, depth + 1);
        if (!n->u.body)
            d->err = true;
        break;
    case N_SUBSHELL:
    case N_GROUP:
        n->u.body = dec_node(d, a, depth + 1);
        break;
    case N_TIME:
        n->u.time.posix = dec_u8(d) != 0;
        n->u.time.body = dec_node(d, a, depth + 1);
        break;
    case N_ARITH:
        /* eval_node() reads n->u.arith->u.arith: one P_ARITH part. */
        n->u.arith = dec_parts(d, a, depth + 1);
        if (!n->u.arith || n->u.arith->kind != P_ARITH || n->u.arith->next)
            d->err = true;
        break;
    case N_COND:
        n->u.cond = dec_cond(d, a, depth + 1);
        if (!n->u.cond)
            d->err = true;
        break;
    case N_IF:
        n->u.if_.cond = dec_node(d, a, depth + 1);
        n->u.if_.then_part = dec_node(d, a, depth + 1);
        n->u.if_.else_part = dec_node(d, a, depth + 1);
        break;
    case N_WHILE:
    case N_UNTIL:
        n->u.loop.cond = dec_node(d, a, depth + 1);
        n->u.loop.body = dec_node(d, a, depth + 1);
        break;
    case N_FOR:
        n->u.for_.var = dec_cstr(d, a);
        n->u.for_.has_in = dec_u8(d) != 0;
        n->u.for_.menu = dec_u8(d) != 0;
        n->u.for_.words = dec_words(d, a, depth + 1);
        n->u.for_.body = dec_node(d, a, depth + 1);
        if (!n->u.for_.var || !is_name(n->u.for_.var))
            d->err = true;
        break;
    case N_CASE: {
        n->u.case_.subject = dec_word(d, a, depth + 1);
        uint32_t count = dec_u32(d);
        if (d->err || !n->u.case_.subject || count > ZBC_MAX_COUNT) {
            d->err = true;
            return nullptr;
        }
        caseitem **tail = &n->u.case_.items;
        for (uint32_t i = 0; i < count && !d->err; i++) {
            caseitem *ci = arena_alloc(a, sizeof *ci);
            *ci = (caseitem){0};
            ci->fallthrough = dec_u8(d) != 0;
            ci->patterns = dec_words(d, a, depth + 1);
            ci->body = dec_node(d, a, depth + 1);
            *tail = ci;
            tail = &ci->next;
        }
        break;
    }
    case N_FUNC: {
        n->u.func.name = dec_cstr(d, a);
        n->u.func.ksh = dec_u8(d) != 0;
        if (d->err || !n->u.func.name || !is_name(n->u.func.name)) {
            d->err = true;
            return nullptr;
        }
        arena *fa = arena_new();
        d->funcs = xrealloc(d->funcs, (d->nfuncs + 1) * sizeof *d->funcs);
        d->funcs[d->nfuncs++] = fa;
        n->u.func.arena = fa;
        n->u.func.body = dec_node(d, fa, depth + 1);
        if (d->err || !n->u.func.body) {
            d->err = true;
            return nullptr;
        }
        break;
    }
    }
    return n;
}

[[nodiscard]] bool zbc_decode(const unsigned char *buf, size_t len, arena *a,
                              node ***out, size_t *ncmds) {
    if (!buf || len < ZBC_HEADER_LEN || !zbc_is_magic(buf, len))
        return false;
    zdec d = {.buf = buf, .len = len, .pos = 4};
    uint8_t ver = dec_u8(&d);
    (void)dec_u8(&d);
    (void)dec_u16(&d);
    uint32_t count = dec_u32(&d);
    uint32_t slen = dec_u32(&d);
    if (d.err || ver != ZBC_VERSION || count > ZBC_MAX_COUNT ||
        (size_t)slen > len - d.pos)
        return false;

    d.root_arena = a;
    if (slen > 0) {
        char *pool = arena_alloc(a, slen);
        memcpy(pool, buf + d.pos, slen);
        d.strtab = pool;
    }
    d.strtab_len = slen;
    d.pos += slen;

    node **cmds = nullptr;
    if (count > 0) {
        size_t bytes = 0;
        if (zash_ckd_mul(&bytes, (size_t)count, sizeof *cmds))
            return false;
        cmds = arena_alloc(a, bytes);
        for (uint32_t i = 0; i < count && !d.err; i++)
            cmds[i] = dec_node(&d, a, 0);
    }
    bool ok = !d.err && d.pos == d.len;
    /* On success each arena is owned by its N_FUNC node, and
     * zbc_free_funcs() drops that reference. */
    for (size_t i = 0; !ok && i < d.nfuncs; i++)
        arena_unref(d.funcs[i]);
    free(d.funcs);
    if (!ok)
        return false;
    *out = cmds;
    *ncmds = count;
    return true;
}

/* ---- disassembler (`zashc -l`) --------------------------------------- */

static const char *node_kind_name(node_kind k) {
    static const char *const names[] = {
        [N_SIMPLE] = "SIMPLE", [N_PIPE] = "PIPE",         [N_AND] = "AND",
        [N_OR] = "OR",         [N_SEQ] = "SEQ",           [N_NOT] = "NOT",
        [N_BG] = "BG",         [N_SUBSHELL] = "SUBSHELL", [N_GROUP] = "GROUP",
        [N_IF] = "IF",         [N_WHILE] = "WHILE",       [N_UNTIL] = "UNTIL",
        [N_FOR] = "FOR",       [N_CASE] = "CASE",         [N_FUNC] = "FUNC",
        [N_ARITH] = "ARITH",   [N_COND] = "COND",         [N_TIME] = "TIME",
    };
    return k <= N_TIME ? names[k] : "?";
}

static void disasm_node(const node *n, int indent) {
    if (!n || indent > 64)
        return;
    for (int i = 0; i < indent; i++)
        out_puts(&out1, "  ");
    out_printf(&out1, "[L%d] %s", n->lineno, node_kind_name(n->kind));
    if (n->kind == N_SIMPLE && n->u.simple.args && n->u.simple.args->plain)
        out_printf(&out1, " %s", n->u.simple.args->plain);
    else if (n->kind == N_FUNC && n->u.func.name)
        out_printf(&out1, " %s()", n->u.func.name);
    else if (n->kind == N_FOR && n->u.for_.var)
        out_printf(&out1, " %s", n->u.for_.var);
    out_putc(&out1, '\n');

    switch (n->kind) {
    case N_PIPE:
        for (int i = 0; i < n->u.pipe.n; i++)
            disasm_node(n->u.pipe.cmds[i], indent + 1);
        break;
    case N_AND:
    case N_OR:
    case N_SEQ:
        disasm_node(n->u.bin.left, indent + 1);
        disasm_node(n->u.bin.right, indent + 1);
        break;
    case N_NOT:
    case N_BG:
    case N_SUBSHELL:
    case N_GROUP:
        disasm_node(n->u.body, indent + 1);
        break;
    case N_TIME:
        disasm_node(n->u.time.body, indent + 1);
        break;
    case N_IF:
        disasm_node(n->u.if_.cond, indent + 1);
        disasm_node(n->u.if_.then_part, indent + 1);
        disasm_node(n->u.if_.else_part, indent + 1);
        break;
    case N_WHILE:
    case N_UNTIL:
        disasm_node(n->u.loop.cond, indent + 1);
        disasm_node(n->u.loop.body, indent + 1);
        break;
    case N_FOR:
        disasm_node(n->u.for_.body, indent + 1);
        break;
    case N_CASE:
        for (const caseitem *ci = n->u.case_.items; ci; ci = ci->next)
            disasm_node(ci->body, indent + 1);
        break;
    case N_FUNC:
        disasm_node(n->u.func.body, indent + 1);
        break;
    default:
        break;
    }
}

void zbc_disasm(node *const *cmds, size_t ncmds) {
    out_printf(&out1, "; zashc IR v%u (%zu top-level command%s)\n",
               (unsigned)ZBC_VERSION, ncmds, ncmds == 1 ? "" : "s");
    for (size_t i = 0; i < ncmds; i++)
        disasm_node(cmds[i], 0);
    out_flush(&out1);
}

/* A command can sit anywhere a word can (`$(f() { :; })`), so releasing
 * the function arenas walks the whole tree, not just the command nodes.
 * The decoder bounded the depth; the walk keeps its own guard (4.2). */
static constexpr int FREE_MAX_DEPTH = 4 * ZBC_MAX_DEPTH;

static void free_node(node *n, int depth);

static void free_parts(wpart *p, int depth) {
    if (depth > FREE_MAX_DEPTH)
        return;
    for (; p; p = p->next) {
        switch (p->kind) {
        case P_LIT:
            break;
        case P_PARAM:
            free_parts(p->u.param->arg, depth + 1);
            break;
        case P_CMDSUB:
            free_node(p->u.cmd, depth + 1);
            break;
        case P_ARITH:
            free_parts(p->u.arith, depth + 1);
            break;
        }
    }
}

static void free_words(word *w, int depth) {
    for (; w; w = w->next)
        free_parts(w->parts, depth + 1);
}

static void free_cond(cond *c, int depth) {
    if (!c || depth > FREE_MAX_DEPTH)
        return;
    free_cond(c->left, depth + 1);
    free_cond(c->right, depth + 1);
    if (c->a)
        free_parts(c->a->parts, depth + 1);
    if (c->b)
        free_parts(c->b->parts, depth + 1);
}

/**
 * @brief Drop the decoder's reference to every function arena under @p n.
 *
 * A function that was defined keeps its arena alive through the reference
 * func_define() took.
 */
static void free_node(node *n, int depth) {
    if (!n || depth > FREE_MAX_DEPTH)
        return;
    for (redir *r = n->redirs; r; r = r->next) {
        if (r->target)
            free_parts(r->target->parts, depth + 1);
    }
    switch (n->kind) {
    case N_SIMPLE:
        free_words(n->u.simple.assigns, depth + 1);
        free_words(n->u.simple.args, depth + 1);
        break;
    case N_PIPE:
        for (int i = 0; i < n->u.pipe.n; i++)
            free_node(n->u.pipe.cmds[i], depth + 1);
        break;
    case N_AND:
    case N_OR:
    case N_SEQ:
        free_node(n->u.bin.left, depth + 1);
        free_node(n->u.bin.right, depth + 1);
        break;
    case N_NOT:
    case N_BG:
    case N_SUBSHELL:
    case N_GROUP:
        free_node(n->u.body, depth + 1);
        break;
    case N_TIME:
        free_node(n->u.time.body, depth + 1);
        break;
    case N_IF:
        free_node(n->u.if_.cond, depth + 1);
        free_node(n->u.if_.then_part, depth + 1);
        free_node(n->u.if_.else_part, depth + 1);
        break;
    case N_WHILE:
    case N_UNTIL:
        free_node(n->u.loop.cond, depth + 1);
        free_node(n->u.loop.body, depth + 1);
        break;
    case N_FOR:
        free_words(n->u.for_.words, depth + 1);
        free_node(n->u.for_.body, depth + 1);
        break;
    case N_CASE:
        if (n->u.case_.subject)
            free_parts(n->u.case_.subject->parts, depth + 1);
        for (caseitem *ci = n->u.case_.items; ci; ci = ci->next) {
            free_words(ci->patterns, depth + 1);
            free_node(ci->body, depth + 1);
        }
        break;
    case N_FUNC:
        free_node(n->u.func.body, depth + 1);
        if (n->u.func.arena) {
            arena_unref(n->u.func.arena);
            n->u.func.arena = nullptr;
        }
        break;
    case N_ARITH:
        free_parts(n->u.arith, depth + 1);
        break;
    case N_COND:
        free_cond(n->u.cond, depth + 1);
        break;
    }
}

void zbc_free_funcs(node *const *cmds, size_t ncmds) {
    for (size_t i = 0; i < ncmds; i++)
        free_node(cmds[i], 0);
}
