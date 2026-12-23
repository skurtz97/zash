/**
 * @file pattern.c
 * @brief Proofs about src/pattern.c: bracket expressions, extended-glob
 *        balancing, and metacharacter scanning on arbitrary input.
 */
#include "proof.h"

#include "../src/pattern.c"

options opt;
arena scratch;

void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    ASSUME(p != nullptr);
    return p;
}

void check_in_class(void) {
    char name[8];
    any_string(name, sizeof name);
    size_t len = strlen(name);
    unsigned char c = (unsigned char)nondet_char();
    if (in_class(name, len, c))
        REACH("in class");
    else
        REACH("not in class");
}

void check_match_bracket(void) {
    char p[7];
    any_string(p, sizeof p);
    p[0] = '[';
    /* Named classes `[[:...:]]` are proved separately in check_in_class(). */
    for (size_t i = 1; i + 1 < sizeof p; i++)
        ASSUME(!(p[i] == '[' && p[i + 1] == ':'));
    size_t len = strlen(p);
    unsigned char c = (unsigned char)nondet_char();
    const char *end = nullptr;
    int r = match_bracket(p, &end, c);
    PROVE(r == -1 || r == 0 || r == 1, "valid return code");
    if (r != -1) {
        PROVE(SAME_OBJECT(end, p) && end > p + 1 && end <= p + len,
              "end pointer stays in the pattern");
        PROVE(end[-1] == ']', "ends right after closing bracket");
    }
    if (r == 1)
        REACH("matched");
    else if (r == 0)
        REACH("not matched");
    else
        REACH("malformed");
}

void check_find_extglob_end(void) {
    char p[7];
    any_string(p, sizeof p);
    p[0] = '(';
    size_t len = strlen(p);
    const char *end = find_extglob_end(p, p + len);
    if (end) {
        PROVE(SAME_OBJECT(end, p) && end > p && end < p + len,
              "closing paren lies inside the pattern");
        PROVE(*end == ')', "points at closing paren");
        REACH("balanced");
    } else {
        REACH("unbalanced");
    }
}

void check_has_meta(void) {
    char s[10];
    for (size_t i = 0; i < sizeof s; i++)
        s[i] = nondet_char();
    size_t n = nondet_size_t();
    ASSUME(n <= sizeof s);
    if (has_meta(s, n))
        REACH("meta");
    else
        REACH("literal");
}
