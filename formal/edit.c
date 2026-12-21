/**
 * @file edit.c
 * @brief Proofs about src/edit_builtin.c: no key can take the cursor out of
 *        the line or the line out of its buffer.
 *
 * Each proof starts from any line, cursor and kill buffer that are in order
 * and shows that they are in order after one key.  They then are after any
 * number of keys, for lines up to the length used here.
 */
#include "proof.h"

/* Copies as plain loops, which stay within the bounds proved here. */
static void *move(void *to, const void *from, size_t n);
#define memmove(to, from, n) move(to, from, n)
#define memcpy(to, from, n) move(to, from, n)

#include "../src/edit_builtin.c"

static constexpr size_t LINE = 6;
static constexpr size_t KILL = 3;

static void *move(void *to, const void *from, size_t n) {
    PROVE(!n || holds(from, n), "a copy may read its source");
    PROVE(!n || holds(to, n), "a copy may write its target");
    char *t = to;
    const char *f = from;
    char tmp[2 * LINE];
    for (size_t i = 0; i < n; i++)
        tmp[i] = f[i];
    for (size_t i = 0; i < n; i++)
        t[i] = tmp[i];
    return to;
}

void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    ASSUME(p != nullptr);
    return p;
}

void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    ASSUME(q != nullptr);
    return q;
}

static char entry[LINE];
static int entries;

int hist_count(void) {
    return entries;
}

const char *hist_entry(int index) {
    return index >= 0 && index < entries ? entry : nullptr;
}

static bool sound(void) {
    return ed.pos <= ed.len && ed.len < ed.cap && holds(ed.buf, ed.cap) &&
           (!ed.kill_len || holds(ed.kill, ed.kill_len));
}

/** @brief Put the editor in any state that is in order. */
static void any_editor(void) {
    size_t cap = nondet_size_t();
    size_t len = nondet_size_t();
    size_t pos = nondet_size_t();
    size_t kill = nondet_size_t();
    ASSUME(cap <= 2 * LINE && len < cap && len <= LINE && pos <= len);
    ASSUME(kill <= KILL);
    any_string(entry, sizeof entry);
    entries = nondet_bool() ? 2 : 0;
    int hidx = nondet_int();
    ASSUME(hidx >= 0 && hidx <= entries);
    ed = (editor){.buf = xmalloc(cap), .len = len, .cap = cap, .pos = pos};
    ed.kill = kill ? xmalloc(kill) : nullptr;
    ed.kill_len = kill;
    ed.hidx = hidx;
    if (hidx < entries) {
        ed.pending = xmalloc(LINE);
        any_string(ed.pending, LINE);
    }
    pager.active = false;
}

static void press(int k) {
    any_editor();
    (void)edit_key(k);
    PROVE(sound(), "the line is in order");
    REACH("the end");
}

void check_edit_insert(void) {
    char text[2];
    any_editor();
    size_t n = nondet_size_t();
    size_t len = ed.len;
    size_t pos = ed.pos;
    ASSUME(n <= sizeof text);
    insert(text, n);
    PROVE(sound(), "the line is in order");
    PROVE(ed.len == len + n && ed.pos == pos + n, "the cursor follows");
    if (n)
        PROVE(ed.buf[pos] == text[0], "the text is at the cursor");
    REACH("the end");
}
/* No line is longer than EDIT_LINE_MAX, whatever is inserted. */
void check_edit_limit(void) {
    char text[1];
    ed.len = ed.pos = nondet_size_t();
    size_t len = ed.len;
    size_t n = nondet_size_t();
    ASSUME(len <= EDIT_LINE_MAX && n > EDIT_LINE_MAX - len);
    insert(text, n);
    PROVE(ed.len == len, "too much is refused");
    REACH("the end");
}
/* One key to a proof, so that the solver sees the code of that one only. */
void check_edit_yank(void) {
    press(CH_CTRL_Y);
}
void check_edit_move(void) {
    any_editor();
    size_t len = ed.len;
    size_t left = prev_char(ed.pos);
    size_t right = next_char(ed.pos);
    PROVE(left <= ed.pos && (left < ed.pos || !ed.pos), "left goes left");
    PROVE(right <= len && (right > ed.pos || ed.pos == len),
          "right goes right");
    PROVE(word_left(ed.pos) <= ed.pos, "word left goes left");
    size_t word = word_right(ed.pos);
    PROVE(word >= ed.pos && word <= len, "word right stays in the line");
    REACH("the end");
}
void check_edit_erase(void) {
    press(CH_CTRL_H);
}
void check_edit_delete(void) {
    press(CH_CTRL_D);
}
void check_edit_kill_end(void) {
    press(CH_CTRL_K);
}
void check_edit_kill_start(void) {
    press(CH_CTRL_U);
}
void check_edit_kill_word(void) {
    press(CH_CTRL_W);
}
void check_edit_kill_next(void) {
    press(K_META + 'd');
}
void check_edit_case(void) {
    press(K_META + 'c');
}
void check_edit_blanks(void) {
    press(K_META + '\\');
}
void check_edit_swap_chars(void) {
    press(CH_CTRL_T);
}
void check_edit_swap_words(void) {
    press(K_META + 't');
}
void check_edit_last_word(void) {
    press(K_META + '.');
}
/* An entry or the line being typed, from any to any. */
void check_edit_history(void) {
    any_editor();
    bool shown = show_history(nondet_int());
    PROVE(sound(), "the line is in order");
    PROVE(!shown || ed.pos == ed.len, "the cursor is at the end");
    REACH("the end");
    if (shown && ed.hidx == entries)
        REACH("back to the line being typed");
}
