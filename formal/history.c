/**
 * @file history.c
 * @brief Proof about src/history.c: the words of an entry.
 */
#include "proof.h"

#include "../src/history.c"

void check_hx_words(void) {
    char s[9];
    const char *word[4];
    size_t len[4];
    any_string(s, sizeof s);
    size_t total = strlen(s);
    int n = hx_words(s, word, len, 4);
    PROVE(n >= 0 && n <= 4, "no more words than there is room for");
    for (int i = 0; i < n; i++) {
        size_t at = (size_t)(word[i] - s);
        PROVE(SAME_OBJECT(word[i], s) && len[i] >= 1 && at + len[i] <= total,
              "a word lies in the entry");
        if (i)
            PROVE(word[i] >= word[i - 1] + len[i - 1], "words are in order");
    }
    REACH("the end");
    if (n == 4)
        REACH("the table is full");
}
