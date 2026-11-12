/*
 * ast.h: the parse tree.
 *
 * Words are kept as lists of typed parts rather than as strings with
 * in-band quoting bytes.  The traditional Almquist encoding reserves byte
 * values (0x81 and up) that are ordinary letters in EBCDIC; a typed tree
 * has no such values and is the same in either character set.
 */
#ifndef ZASH_AST_H
#define ZASH_AST_H

#include "shell.h"

struct node;

enum part_kind : unsigned char { P_LIT, P_PARAM, P_CMDSUB, P_ARITH };

struct wpart {
    struct wpart *next;
    enum part_kind kind;
    bool quoted; /* result is not split or globbed */
    union {
        struct {
            const char *s;
            size_t len;
        } lit;
        struct param *param;
        struct node *cmd;    /* P_CMDSUB; nullptr for an empty $() */
        struct wpart *arith; /* P_ARITH: the expression text */
    } u;
};

enum param_type : unsigned char { PT_VAR, PT_POS, PT_SPECIAL };

enum param_op : unsigned char {
    PS_NORMAL,
    PS_LENGTH,   /* ${#x}  */
    PS_MINUS,    /* ${x-w} */
    PS_EQUAL,    /* ${x=w} */
    PS_QUESTION, /* ${x?w} */
    PS_PLUS,     /* ${x+w} */
    PS_TRIML,    /* ${x#w} */
    PS_TRIMLL,   /* ${x##w} */
    PS_TRIMR,    /* ${x%w} */
    PS_TRIMRR    /* ${x%%w} */
};

struct param {
    const char *name;
    size_t nlen;
    enum param_type type;
    enum param_op op;
    bool colon;   /* the ":" form: treat empty as unset */
    char special; /* PT_SPECIAL: one of @ * # ? - $ ! */
    int pos;      /* PT_POS */
    struct wpart *arg;
};

struct word {
    struct word *next;
    struct wpart *parts;
    const char *plain; /* set when the word is this exact string as written */
    size_t assign_len; /* length of NAME when the word looks like NAME=... */
};

enum redir_op : unsigned char {
    R_IN,      /* <   */
    R_OUT,     /* >   */
    R_CLOBBER, /* >|  */
    R_APPEND,  /* >>  */
    R_RDWR,    /* <>  */
    R_DUPIN,   /* <&  */
    R_DUPOUT,  /* >&  */
    R_HERE     /* << and <<- */
};

struct redir {
    struct redir *next;
    int fd;
    enum redir_op op;
    struct word *target; /* file name, fd number, or here-document body */
};

struct caseitem {
    struct caseitem *next;
    struct word *patterns;
    struct node *body;
};

enum node_kind : unsigned char {
    N_SIMPLE,
    N_PIPE,
    N_AND,
    N_OR,
    N_SEQ,
    N_NOT,
    N_BG,
    N_SUBSHELL,
    N_GROUP,
    N_IF,
    N_WHILE,
    N_UNTIL,
    N_FOR,
    N_CASE,
    N_FUNC
};

struct node {
    enum node_kind kind;
    int lineno;
    struct redir *redirs;
    union {
        struct {
            struct word *assigns;
            struct word *args;
        } simple;
        struct {
            struct node **cmds;
            int n;
        } pipe;
        struct {
            struct node *left;
            struct node *right;
        } bin;             /* N_AND, N_OR, N_SEQ */
        struct node *body; /* N_NOT, N_BG, N_SUBSHELL, N_GROUP */
        struct {
            struct node *cond;
            struct node *then_part;
            struct node *else_part;
        } if_;
        struct {
            struct node *cond;
            struct node *body;
        } loop;
        struct {
            const char *var;
            struct word *words;
            bool has_in;
            struct node *body;
        } for_;
        struct {
            struct word *subject;
            struct caseitem *items;
        } case_;
        struct {
            const char *name;
            struct node *body;
            struct arena *arena; /* owns the body */
        } func;
    } u;
};

#endif
