# Formal Verification with ESBMC

Where zash stands with [ESBMC](https://esbmc.org/) (Efficient SMT-Based Bounded Model Checker), how to run and write proofs, and where we plan to expand coverage.

## 1. Where We Stand

zash uses ESBMC (v8.9.0, Bitwuzla SMT solver) to mathematically prove memory safety, absence of undefined behavior (signed/unsigned overflow, invalid shifts, out-of-bounds reads/writes, null dereferences), and functional invariants on security- and correctness-critical C functions for **every possible input** up to a bounded size.

Per `STANDARDS.md` Section 4.4, passing `lua build.lua prove` is required for every release:

- **Release CI (`.github/workflows/release.yml`):** Automatically downloads ESBMC v8.9 (pinned by SHA-256) and runs `sh formal/run.sh -j "$(nproc)"` on every `release/*` pull request and `v*` tag (and on manual `workflow_dispatch`).
- **Local run:** `lua build.lua prove` (runs `sh formal/run.sh -j 4` by default; override parallelism with `PROOFJOBS=N` or prover path with `ESBMC=/path/to/esbmc`).
- **Solver:** `Bitwuzla` (`--bitwuzla`) is required by default in `formal/run.sh`. With Z3 alone, five proofs time out at 300 s that Bitwuzla solves in 25 s or less.

### Current Proof Inventory (59 Proofs Across 12 Modules)

| Harness | Target source | Proofs | What is proved |
|---|---|---|---|
| `formal/util.c` | `src/util.c` | 9 (`checked_math`, `fmt_int`, `is_name`, `arena_alloc`, `arena_release`, `arena_grow`, `arena_grow_empty`, `sb_reserve`, `strbuf`) | `ckd_add`/`ckd_sub`/`ckd_mul` exactness; `fmt_int` buffer bounds on extremes (`0`, `+/-1`, `INTMAX_MIN/MAX`); `is_name`/`name_len` agreement; bump-arena alignment, non-overlap, mark/release restoration, in-place/moved growth, empty-arena allocation, and `SIZE_MAX` wrap safety; `strbuf` capacity/NUL-termination and byte preservation across growth. |
| `formal/arith.c` | `src/arith.c` | 4 (`operators`, `power`, `scan_decimal`, `scan_base`) | All binary operators on arbitrary `intmax_t` (`INTMAX_MIN / -1` wraps, `x % -1 == 0`, `x / 0` only when `noeval`, comparisons return `0`/`1`); `**` termination for any exponent; decimal and `base#digits` (`2..64`) scanner bounds and digit consumption. |
| `formal/edit.c` | `src/edit_builtin.c` | 16 (`edit_insert`, `edit_limit`, `edit_move`, `edit_yank`, `edit_erase`, `edit_delete`, `edit_kill_end`, `edit_kill_start`, `edit_kill_word`, `edit_kill_next`, `edit_case`, `edit_blanks`, `edit_swap_chars`, `edit_swap_words`, `edit_last_word`, `edit_history`) | Inductive invariant: starting from any valid editor state (`pos <= len < cap`, valid `buf` and `kill` buffers), every editing key leaves the state valid, stays within `EDIT_LINE_MAX`, and performs no out-of-bounds `memcpy`/`memmove`. |
| `formal/mvsfmt.c` | `src/mvsfmt.c` | 7 (`mvs_name`, `mvs_split`, `tiot_parse`, `csi_parse`, `csi_long`, `pds_block`, `pds_block_end`) | Arbitrary untrusted binary records from MVS TIOT, Catalog Search Interface (CSI, including entries >= 256 bytes), and PDS directory blocks (including max-length entries at block end) never read out of bounds or emit names exceeding `MVS_DSN_MAX` / 8-byte member limits. |
| `formal/pattern.c` | `src/pattern.c` | 4 (`in_class`, `match_bracket`, `find_extglob_end`, `has_meta`) | Named character-class lookup, bracket-expression parsing (`[a-z]`, `[!...]`, `[=a=]`, `[.a.]`) return/end-pointer bounds, extended-glob `(...)` delimiter matching, and metacharacter scanning on arbitrary bytes (including embedded NULs and trailing backslashes). |
| `formal/printf.c` | `src/printf.c` | 4 (`out_escaped`, `read_number`, `put_int_bits`, `put_int_dec`) | Backslash-escape decoding and `\c` echo-mode invariant, width/precision parser bounds against `WIDTH_MAX`, and hand-written integer formatting (`o`/`x`/`X`/`d`/`u`) buffer bounds and minimum-width guarantees. |
| `formal/vector.c` | `src/vector.h` | 5 (`vec_find`, `vec_find_set16`, `vec_has_pair`, `vec_memeq_case`, `vec_memmem`) | Scalar fallback equivalence against byte-by-byte references for `simd_find_any4`/`simd_has_any4`, `simd_find_set16`/`simd_find_set16_or_0`, `simd_has_pair`, `simd_memeq`, `simd_ascii_upper`/`simd_ascii_lower`, and `simd_memmem`. |
| `formal/parser.c` | `src/parser.c` | 4 (`read_escape_digits`, `read_ansi_quoted`, `new_param`, `cond_ops`) | Octal/hex escape digit bounds and cursor safety; `$'...'` ANSI-C quoting buffer capacity, empty-quoted recording, and NUL handling; parameter classification (`PT_POS`/`PT_SPECIAL`/`PT_VAR`); and `[[ ]]` unary/binary operator lookup bounds. |
| `formal/expand.c` | `src/expand.c` | 3 (`find_first_last`, `trim_literal`, `substr_bounds`) | First/last literal substring search exactness and bounds; fast literal trim pointer/length bounds across all four `PS_TRIM*` operators; and `${x:off:len}` substring slice bounds with zero signed overflow on arbitrary `intmax_t` offsets and lengths. |
| `formal/history.c` | `src/history.c` | 1 (`hx_words`) | Word splitting stays within the entry string, never exceeds table capacity, and produces non-empty ordered slices. |
| `formal/interact.c` | `src/interact.c` | 1 (`esc_seq`) | ANSI/OSC escape sequence length scanner (`esc_seq_len`) always returns `1 <= n <= strlen(s)` so `prompt_width()` never steps past NUL. |
| `formal/sys_zos.c` | `src/sys_zos.c` | 1 (`le_size`) | Language Environment `STACK64` size parser (`K`/`M`/`G` suffixes) never overflows and returns either `0` or the exact mathematical value. |

*(Total: 59 proof functions across 12 files; all 59 hold under Bitwuzla.)*

---

## 2. Tutorial: How zash Uses ESBMC

### Running Proofs

```sh
# Run all proofs in parallel (4 jobs by default)
lua build.lua prove

# Control parallelism
lua build.lua prove PROOFJOBS=8

# Run one or a few proofs directly while iterating
sh formal/run.sh scan_decimal
sh formal/run.sh -j 4 mvs_split csi_parse csi_long

# Override timeout (default 300 s per run) or solver
PROOF_LIMIT=60 sh formal/run.sh edit_swap_words
SOLVER=z3 sh formal/run.sh is_name
```

### How a Proof Harness Works

Each harness in `formal/<module>.c` follows a uniform pattern:

1. **Include `formal/proof.h` first**, then `#include "../src/<module>.c"` directly. Including the `.c` file lets the harness prove `static` internal functions without exposing them in headers.
2. **Use `formal/proof.h` primitives:**
   - **Symbolic inputs:** `nondet_char()`, `nondet_bool()`, `nondet_int()`, `nondet_uint()`, `nondet_size_t()`, `nondet_intmax_t()`, and `any_string(buf, sizeof buf)` (fills `buf[0..size-2]` with arbitrary symbolic bytes and NUL-terminates `buf[size-1]`).
   - **Preconditions (`ASSUME(cond)`):** Restricts the solver to valid inputs (e.g., `ASSUME(len <= sizeof buf)`).
   - **Postconditions (`PROVE(cond, "why")`):** Asserts properties that must hold for *all* inputs satisfying the assumptions.
   - **Memory-object predicates:** `SAME_OBJECT(p, q)`, `OFFSET(p)`, `OBJECT_SIZE(p)`, and `holds(p, n)` (checks that `n` bytes starting at `p` lie inside a single allocated object).
   - **Reachability marks (`REACH("label")`):** Proves that the proof actually reached the interesting code paths and did not vacuously succeed due to a contradictory `ASSUME(...)` or early exit.
3. **Two-pass verification in `formal/run.sh`:**
   - **Pass 1 (Correctness + UB):** Runs ESBMC with `--overflow-check --ub-shift-check --unwind N --unwindsetname LOOPS` and expects `VERIFICATION SUCCESSFUL`. Unwinding assertions remain enabled, so if any loop can execute more than `N - 1` iterations, ESBMC fails rather than silently truncating the proof.
   - **Pass 2 (Reachability):** Re-runs ESBMC with `-DZASH_REACH --multi-property --no-standard-checks`. Under `ZASH_REACH`, `PROVE()` becomes a no-op and every `REACH(label)` becomes `__ESBMC_assert(0, "reach: " label)`. `run.sh` requires **every** `REACH()` mark to **fail** (meaning the solver found at least one concrete input that reaches it). If any `REACH()` passes, the proof is vacuously dead and `run.sh` reports `FAIL`.

### Step-by-Step: Writing a New Proof

Suppose you want to prove a parser helper `foo_parse(const char *s, size_t len)` in `src/foo.c`:

1. **Create or edit `formal/foo.c`:**
   ```c
   #include "proof.h"

   #include "../src/foo.c"

   void check_foo_parse(void) {
       char s[12];
       any_string(s, sizeof s);
       size_t len = strlen(s);
       size_t n = foo_parse(s, len);
       PROVE(n <= len, "parsed length stays within input");
       REACH("the end");
       if (n > 0)
           REACH("non-empty match");
   }
   ```
   - Provide minimal stubs only for external symbols referenced by `src/foo.c` (e.g., `sh_error` calling `ASSUME(0)` because raising an error does not return to the caller).
   - Keep symbolic input sizes small enough to solve in seconds, but **large enough to cross every interesting boundary** (e.g., `formal/arith.c` uses `char s[24]` to exceed the 18-digit fast path; `formal/mvsfmt.c` uses `work[330]` in `check_csi_long` to exercise 256+ byte entries).

2. **Register the proof in `formal/run.sh`:**
   Add a `prove` line inside `all()` with the tightest unwinding bound that covers all loops:
   ```sh
   prove foo 14 foo_parse
   ```
   If a specific helper loop (like `strchr` scanning a constant table) needs a larger bound than the rest of the proof, set `loops=$STRCHR,my_helper:0:20` before the `prove` line and reset `loops=$STRCHR` afterward.

3. **Run and verify the proof:**
   ```sh
   sh formal/run.sh foo_parse
   ```
   If ESBMC fails, re-run manually without `--quiet` (or inspect the counterexample trace) to see the exact failing input:
   ```sh
   esbmc --bitwuzla --std c23 -D_XOPEN_SOURCE=700 -D_DEFAULT_SOURCE -Isrc \
       --overflow-check --ub-shift-check --unwind 14 \
       --function check_foo_parse formal/foo.c
   ```

4. **Mandatory bug-planting sanity check (`STANDARDS.md` Section 4.4):**
   Before trusting a new green proof, temporarily plant a deliberate bug in the target function (e.g., an off-by-one `<=` -> `<` or removing a bounds check) and confirm that `sh formal/run.sh foo_parse` **catches it and fails**. Revert the planted bug and re-verify that it passes.

### Modeling Tricks Used in zash

- **Symbolic `memcpy` via a witness byte (`formal/util.c`):** Copying a symbolic length `n` in a loop explodes solver state. `formal/util.c` replaces `memcpy` with `copy()`, which proves `holds(from, n)` and `holds(to, n)` and then copies only a single nondeterministic byte `witness < n`. Because `witness` is universally quantified by the solver, proving `q[witness] == 'x'` proves that *every* byte was preserved.
- **Unreachable exits:** Functions that terminate the process or `longjmp` (`_exit`, `sh_error`) are modeled as `ASSUME(0)` so ESBMC stops exploring paths after them.
- **z/OS header shim (`formal/sys_zos.c`):** Pass `-Itests/tools/zos-shim --include-file tests/tools/zos-shim/zos_shim.h` via `flags` in `formal/run.sh` to verify z/OS-only C code on Linux.

### Common Pitfalls

- **Unwinding assertion failure:** Means a loop can run more iterations than `--unwind N - 1`. Either raise `N` (or add a targeted `--unwindsetname fn:loop_id:bound`), or check whether the code actually has an unintended unbounded loop.
- **Vacuous proof (`REACH` fails in pass 2):** Check for overly tight `ASSUME()` clauses or an early return that prevents reaching the `REACH()` line.
- **Solver timeout:** Shrink buffer size while keeping all boundary cases reachable, split a monolithic proof into one-operation-per-function proofs (as `formal/edit.c` does: one key per `check_edit_*` function), or replace symbolic division/multiplication with a narrower type or witness check.

---

## 3. Where We Want to Go

1. **Prove empty-arena allocation (`src/util.c`):** `formal/util.c` currently starts from `used_arena()` because `arena_alloc()` subtracts `a->end - a->next` on a zero-initialized (`nullptr`) arena. Guarding `if (!a->head || ...)` in `arena_alloc()` removes that C23 UB and lets `check_arena_alloc` cover empty arenas directly.
2. **Pattern matcher (`src/pattern.c`) and glob expansion:** Prove bounded termination and zero out-of-bounds reads in `pat_match()` (including bracket expressions `[...]`, character classes, and extended globs `*(...)`, `@(...)`, `!(...)`), which process untrusted filenames and user patterns.
3. **`printf` format engine (`src/printf.c`):** Now that `src/printf.c` formats integers and strings directly without `snprintf`, prove that format-specifier parsing, width/precision handling, and buffer writes never overflow or read past NUL.
4. **Input / lexer / parameter-expansion primitives (`src/parser.c`, `src/expand.c`):** Target self-contained pure helpers (e.g., `$'...'` ANSI-C escape decoding, quote-mask bookkeeping, parameter-name/number parsing) with small bounded buffers.
5. **Scalar-vs-SIMD equivalence for `vector.h` algorithms:** While ESBMC does not model z/Architecture inline assembler, the algorithmic logic of `simd_memmem`, `simd_strpbrk`, and future portable vector helpers can be proved equivalent to reference loops for all lengths and alignments up to 32 bytes.
6. **Tighter CI feedback:** Keep the full proof suite on `release/*` PRs and tags, and consider running a fast subset (or proofs touched by changed `src/` files) on regular PRs when `formal/` or its target `src/` files change.
