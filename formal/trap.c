/**
 * @file trap.c
 * @brief Proof about src/trap.c: signal name/number parsing and
 *        signal_name()/signal_number() round-tripping.
 */
#include "proof.h"

#include "../src/trap.c"

bool parse_long(const char *s, long *out) {
    if (!s[0] || !isdigit((unsigned char)s[0]))
        return false;
    long v = 0;
    for (size_t i = 0; s[i]; i++) {
        if (!isdigit((unsigned char)s[i]))
            return false;
        if (v > 1000)
            return false;
        v = v * 10 + (s[i] - '0');
    }
    *out = v;
    return true;
}

void check_signal_lookup(void) {
    /* 1. Arbitrary symbolic string never reads OOB and returns a valid code. */
    char s[10];
    any_string(s, sizeof s);
    int sig = signal_number(s);
    PROVE(sig == -1 || (sig >= 0 && sig <= MAXSIG) || sig == TRAP_ERR ||
              sig == TRAP_DEBUG,
          "signal_number returns valid signal or -1");
    if (isdigit((unsigned char)s[0]) && sig >= 0)
        REACH("numeric");
    if (sig == 0 && !isdigit((unsigned char)s[0]))
        REACH("exit");
    if (sig == TRAP_ERR)
        REACH("err");
    if (sig == TRAP_DEBUG)
        REACH("debug");
    if (sig > 0 && sig < TRAP_ERR && !isdigit((unsigned char)s[0]))
        REACH("named signal");
    if (sig == -1)
        REACH("unknown");

    /* 2. Every table entry round-trips through signal_name() ->
     * signal_number(). */
    size_t idx = nondet_size_t();
    ASSUME(idx < ARRAY_LEN(signames));
    int known = signames[idx].sig;
    const char *name = signal_name(known);
    PROVE(name != nullptr, "every signames entry has a name");
    PROVE(signal_number(name) == known, "signal_name/signal_number round-trip");
}
