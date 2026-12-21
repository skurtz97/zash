/**
 * @file interact.c
 * @brief Proof about src/interact.c: escape sequences in a prompt.
 */
#include "proof.h"

#include "../src/interact.c"

/* prompt_width() steps by this length until the NUL: past it, it would read
 * whatever follows the prompt. */
void check_esc_seq(void) {
    char s[12];
    any_string(s, sizeof s);
    s[0] = CH_ESC;
    size_t n = esc_seq_len(s);
    PROVE(n >= 1 && n <= strlen(s), "the sequence ends in the prompt");
    REACH("the end");
    if (s[1] == ']' && n > 4 && s[n - 1] == '\\')
        REACH("a title that ends with ST");
}
