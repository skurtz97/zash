# Formal Verification with ESBMC

Where zash stands with [ESBMC](https://esbmc.org/) (Efficient SMT-Based Bounded Model Checker), how to run and write proofs, and where we plan to expand coverage.

## 1. Where We Stand

zash uses ESBMC (v8.9.0, Bitwuzla SMT solver) to mathematically prove memory safety, absence of undefined behavior (signed/unsigned overflow, invalid shifts, out-of-bounds reads/writes, null dereferences), and functional invariants on security- and correctness-critical C functions for **every possible input** up to a bounded size.

Per `STANDARDS.md` Section 4.4, passing `./build.sh prove` is required for every release:

- **Release CI (`.github/workflows/release.yml`):** Automatically downloads ESBMC v8.9 (pinned by SHA-256) and runs `python3 formal/run.py -j "$(nproc)"` on every `release/*` pull request and `v*` tag (and on manual `workflow_dispatch`).
- **Local run:** `./build.sh prove` (runs `python3 formal/run.py -j 4` by default; override parallelism with `PROOFJOBS=N` or prover path with `ESBMC=/path/to/esbmc`).
- **Solver:** `Bitwuzla` (`--bitwuzla`) is required by default in `formal/run.py`. With Z3 alone, five proofs time out at 300 s that Bitwuzla solves in 25 s or less.

### Current Proof Inventory (75 Proofs Across 16 Modules)

| Harness | Target source | Proofs | What is proved |
|---|---|---|---|
| `formal/util.c` | `src/util.c` | 12 (`checked_math`, `fmt_int`, `is_name`, `arena_alloc`, `arena_release`, `arena_grow`, `arena_grow_empty`, `sb_reserve`, `strbuf`, `next_opt`, `out_quote`, `out_quote_trace`) | `ckd_add`/`ckd_sub`/`ckd_mul` exactness; `fmt_int` buffer bounds on extremes (`0`, `+/-1`, `INTMAX_MIN/MAX`); `is_name`/`name_len` agreement; bump-arena alignment, non-overlap, mark/release restoration, in-place/moved growth, empty-arena allocation, and `SIZE_MAX` wrap safety; `strbuf` capacity/NUL-termination and byte preservation across growth; `next_opt()` option parsing cursor bounds and termination; `out_quote()` quoting invariants; and `out_quote_trace()` guarantee that no raw control byte ever reaches the terminal. |
| `formal/arith.c` | `src/arith.c` | 4 (`operators`, `power`, `scan_decimal`, `scan_base`) | All binary operators on arbitrary `intmax_t` (`INTMAX_MIN / -1` wraps, `x % -1 == 0`, `x / 0` only when `noeval`, comparisons return `0`/`1`); `**` termination for any exponent; decimal and `base#digits` (`2..64`) scanner bounds and digit consumption. |
| `formal/edit.c` | `src/edit_builtin.c` | 16 (`edit_insert`, `edit_limit`, `edit_move`, `edit_yank`, `edit_erase`, `edit_delete`, `edit_kill_end`, `edit_kill_start`, `edit_kill_word`, `edit_kill_next`, `edit_case`, `edit_blanks`, `edit_swap_chars`, `edit_swap_words`, `edit_last_word`, `edit_history`) | Inductive invariant: starting from any valid editor state (`pos <= len < cap`, valid `buf` and `kill` buffers), every editing key leaves the state valid, stays within `EDIT_LINE_MAX`, and performs no out-of-bounds `memcpy`/`memmove`. |
| `formal/mvsfmt.c` | `src/mvsfmt.c` | 7 (`mvs_name`, `mvs_split`, `tiot_parse`, `csi_parse`, `csi_long`, `pds_block`, `pds_block_end`) | Arbitrary untrusted binary records from MVS TIOT, Catalog Search Interface (CSI, including entries >= 256 bytes), and PDS directory blocks (including max-length entries at block end) never read out of bounds or emit names exceeding `MVS_DSN_MAX` / 8-byte member limits. |
| `formal/pattern.c` | `src/pattern.c` | 8 (`in_class`, `match_bracket`, `find_extglob_end`, `has_meta`, `has_extglob`, `posset_add`, `posset_remove`, `posset_scan`) | Named character-class lookup, bracket-expression parsing (`[a-z]`, `[!...]`, `[=a=]`, `[.a.]`) return/end-pointer bounds, extended-glob `(...)` delimiter matching, metacharacter and extended-glob detection on arbitrary bytes (including embedded NULs and trailing backslashes), and the position-set operations of the matcher (fill, add, union, difference, one-sided intersection, next/previous member) against their definition for any member. |
| `formal/printf.c` | `src/printf.c` | 4 (`out_escaped`, `read_number`, `put_int_bits`, `put_int_dec`) | Backslash-escape decoding and `\c` echo-mode invariant, width/precision parser bounds against `WIDTH_MAX`, and hand-written integer formatting (`o`/`x`/`X`/`d`/`u`) buffer bounds and minimum-width guarantees. |
| `formal/vector.c` | `src/vector.h` | 5 (`vec_find`, `vec_find_set16`, `vec_has_pair`, `vec_memeq_case`, `vec_memmem`) | Scalar fallback equivalence against byte-by-byte references for `simd_find_any4`/`simd_has_any4`, `simd_find_set16`/`simd_find_set16_or_0`, `simd_has_pair`, `simd_memeq`, `simd_ascii_upper`/`simd_ascii_lower`, and `simd_memmem`. |
| `formal/parser.c` | `src/parser.c` | 4 (`read_escape_digits`, `read_ansi_quoted`, `new_param`, `cond_ops`) | Octal/hex escape digit bounds and cursor safety; `$'...'` ANSI-C quoting buffer capacity, empty-quoted recording, and NUL handling; parameter classification (`PT_POS`/`PT_SPECIAL`/`PT_VAR`); and `[[ ]]` unary/binary operator lookup bounds. |
| `formal/expand.c` | `src/expand.c` | 3 (`find_first_last`, `trim_literal`, `substr_bounds`) | First/last literal substring search exactness and bounds; fast literal trim pointer/length bounds across all four `PS_TRIM*` operators; and `${x:off:len}` substring slice bounds with zero signed overflow on arbitrary `intmax_t` offsets and lengths. |
| `formal/sys_zos.c` | `src/sys_zos.c` | 4 (`le_size`, `runopts_stack64`, `open_parent_dir`, `mvs_path_plausible`) | Language Environment `STACK64` size parser (`K`/`M`/`G` suffixes) and `_CEE_RUNOPTS` scanner (including word-boundary rejection of prefixed options like `THREADSTACK64`/`XSTACK64`), parent-directory splitting for dirfd-pinned `__chattrat()`, and MVS `//'` / `//DD:` plausibility validation. |
| `formal/builtin.c` | `src/builtin.c` | 2 (`umask_symbolic`, `umask_roundtrip`) | Symbolic `umask` parser bounds (`mask <= 0777` on all inputs including `X`, comma clauses, and `u`/`g`/`o` copy) and full format/parse round-trip identity across all 512 permission masks (`0000..0777`). |
| `formal/var.c` | `src/var.c` | 2 (`fmt_int_base`, `fit_value`) | Base-`2..64` signed integer formatting (`INTMAX_MIN` and arbitrary values, zero overflow, valid base-64 digits) and `typeset -L/-R/-Z` fixed-width value justification/padding/truncation. |
| `formal/sys_posix.c` | `src/sys_posix.c` | 1 (`add_fd_actions`) | Parallel-to-sequential `posix_spawn` descriptor permutation (cycles, chains, closed FDs, identity, and high-FD scratch collisions) matches the requested `fdmap` exactly and closes every allocated scratch descriptor. |
| `formal/trap.c` | `src/trap.c` | 1 (`signal_lookup`) | Signal name/number lookup (`EXIT`, `ERR`, `DEBUG`, `SIG`-prefixed and bare names, numeric strings, and invalid inputs) always returns `-1` or a valid trap/signal slot within `[0, TRAP_MAX]`. |
| `formal/history.c` | `src/history.c` | 1 (`hx_words`) | Word splitting stays within the entry string, never exceeds table capacity, and produces non-empty ordered slices. |
| `formal/interact.c` | `src/interact.c` | 1 (`esc_seq`) | ANSI/OSC escape sequence length scanner (`esc_seq_len`) always returns `1 <= n <= strlen(s)` so `prompt_width()` never steps past NUL. |

*(Total: 75 proof functions across 16 files; all 75 hold under Bitwuzla.)*

---

## 2. Tutorial: How zash Uses ESBMC

### Running Proofs

```sh
# Run all proofs in parallel (4 jobs by default)
./build.sh prove

# Control parallelism
./build.sh prove PROOFJOBS=8

# Run one or a few proofs directly while iterating
python3 formal/run.py scan_decimal
python3 formal/run.py -j 4 mvs_split csi_parse csi_long

# Override timeout (default 300 s per run) or solver
PROOF_LIMIT=60 python3 formal/run.py edit_swap_words
SOLVER=z3 python3 formal/run.py is_name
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
3. **Two-pass verification in `formal/run.py`:**
   - **Pass 1 (Correctness + UB):** Runs ESBMC with `--overflow-check --ub-shift-check --unwind N --unwindsetname LOOPS` and expects `VERIFICATION SUCCESSFUL`. Unwinding assertions remain enabled, so if any loop can execute more than `N - 1` iterations, ESBMC fails rather than silently truncating the proof.
   - **Pass 2 (Reachability):** Re-runs ESBMC with `-DZASH_REACH --multi-property --no-standard-checks --no-unwinding-assertions` (Pass 1 already proved every unwinding assertion). Under `ZASH_REACH`, `PROVE()` becomes a no-op and every `REACH(label)` becomes `__ESBMC_assert(0, "reach: " label)`. `run.py` requires **every** `REACH()` mark to **fail** (meaning the solver found at least one concrete input that reaches it). If any `REACH()` passes, the proof is vacuously dead and `run.py` reports `FAIL`.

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

2. **Register the proof in `formal/run.py`:**
   Add a `group(...)` entry inside `PROOFS` with the tightest unwinding bound that covers all loops:
   ```python
   *group("foo", 14, "foo_parse"),
   ```
   If a specific helper loop (like `strchr` scanning a constant table) needs a larger bound than the rest of the proof, pass `loops=f"{STRCHR},my_helper:0:20"` (remember ESBMC prefixes `static` functions with `<file>@`, e.g., `foo.c@my_helper:0:20`).

3. **Run and verify the proof:**
   ```sh
   python3 formal/run.py foo_parse
   ```
   If ESBMC fails, re-run manually without `--quiet` (or inspect the counterexample trace) to see the exact failing input:
   ```sh
   esbmc --bitwuzla --std c23 -D_XOPEN_SOURCE=700 -D_DEFAULT_SOURCE -Isrc \
       --overflow-check --ub-shift-check --unwind 14 \
       --function check_foo_parse formal/foo.c
   ```

4. **Mandatory bug-planting sanity check (`STANDARDS.md` Section 4.4):**
   Before trusting a new green proof, temporarily plant a deliberate bug in the target function (e.g., an off-by-one `<=` -> `<` or removing a bounds check) and confirm that `python3 formal/run.py foo_parse` **catches it and fails**. Revert the planted bug and re-verify that it passes.

### Modeling Tricks Used in zash

- **Symbolic `memcpy` via a witness byte (`formal/util.c`):** Copying a symbolic length `n` in a loop explodes solver state. `formal/util.c` replaces `memcpy` with `copy()`, which proves `holds(from, n)` and `holds(to, n)` and then copies only a single nondeterministic byte `witness < n`. Because `witness` is universally quantified by the solver, proving `q[witness] == 'x'` proves that *every* byte was preserved.
- **Unreachable exits:** Functions that terminate the process or `longjmp` (`_exit`, `sh_error`) are modeled as `ASSUME(0)` so ESBMC stops exploring paths after them.
- **z/OS header shim (`formal/sys_zos.c`):** Pass `flags=ZOS_FLAGS` (`-Itests/tools/zos-shim --include-file tests/tools/zos-shim/zos_shim.h`) in `formal/run.py` to verify z/OS-only C code on Linux.

### Common Pitfalls

- **Unwinding assertion failure:** Means a loop can run more iterations than `--unwind N - 1`. Either raise `N` (or add a targeted `--unwindsetname fn:loop_id:bound`), or check whether the code actually has an unintended unbounded loop.
- **Vacuous proof (`REACH` fails in pass 2):** Check for overly tight `ASSUME()` clauses or an early return that prevents reaching the `REACH()` line.
- **Solver timeout:** Shrink buffer size while keeping all boundary cases reachable, split a monolithic proof into one-operation-per-function proofs (as `formal/edit.c` does: one key per `check_edit_*` function), or replace symbolic division/multiplication with a narrower type or witness check.

---

## 3. Where We Want to Go

### Completed in v0.8.6

1. **Empty-arena allocation (`src/util.c`):** Guarded `arena_alloc()` against subtracting `nullptr` pointers, removed the `used_arena()` workaround in `formal/util.c`, and proved empty arenas directly.
2. **Pattern matcher helpers (`src/pattern.c`):** Added 4 proofs (`in_class`, `match_bracket`, `find_extglob_end`, `has_meta`).
3. **`printf` format engine (`src/printf.c`):** Added 4 proofs (`out_escaped`, `read_number`, `put_int_bits`, `put_int_dec`).
4. **Input / lexer / parameter-expansion helpers (`src/parser.c`, `src/expand.c`):** Added 4 proofs in `formal/parser.c` (`read_escape_digits`, `read_ansi_quoted`, `new_param`, `cond_ops`) and 3 proofs in `formal/expand.c` (`find_first_last`, `trim_literal`, `substr_bounds` over extracted `substr_range()`).
5. **Scalar-vs-SIMD equivalence (`src/vector.h`):** Added 5 proofs in `formal/vector.c` (`vec_find`, `vec_find_set16`, `vec_has_pair`, `vec_memeq_case`, `vec_memmem`).

### Completed Since v0.8.6 (59 -> 73 Proofs Across 16 Modules)

1. **Four new module harnesses (`sys_posix`, `builtin`, `var`, `trap`):**
   - `formal/sys_posix.c` (`add_fd_actions`): parallel-to-sequential `posix_spawn` descriptor permutation and scratch-FD cleanup.
   - `formal/builtin.c` (`umask_symbolic`, `umask_roundtrip`): symbolic `umask` parsing and full round-trip proof across all 512 masks.
   - `formal/var.c` (`fmt_int_base`, `fit_value`): `2..64` base integer formatting and `typeset -L/-R/-Z` field fitting.
   - `formal/trap.c` (`signal_lookup`): signal name/number lookup bounds.
2. **Expanded existing harnesses (`sys_zos`, `pattern`, `util`):**
   - `formal/sys_zos.c`: added `runopts_stack64`, `open_parent_dir`, and `mvs_path_plausible`.
   - `formal/pattern.c`: added `has_extglob` (which caught and fixed a real `strchr("?*+@!", '\0')` false positive on embedded NULs in `src/pattern.c`) and `memo` (open-addressed hash table + `memo_grow` rehash).
   - `formal/util.c`: added `next_opt`, `out_quote`, and `out_quote_trace` (after replacing `out_printf` octal formatting with direct `out_putc` calls).
3. **Pure-Python proof runner (`formal/run.py`):** Replaced `formal/run.sh` with a self-contained Python 3 runner (`ThreadPoolExecutor`, direct `esbmc` invocation with zero shell overhead, and `--no-unwinding-assertions` on Pass 2 reachability checks).

### Completed Since v0.8.8 (73 -> 75 Proofs)

1. **Position sets of the pattern matcher (`formal/pattern.c`):** The matcher no longer has a memo table, so the `memo` proof is gone. `posset_add`, `posset_remove` and `posset_scan` prove the set operations that replaced it.

### Next Frontiers

1. **Plain glob matching (`match_plain`):** Prove the iterative loop for patterns without an extended group.
2. **Tighter CI feedback:** Keep the full 75-proof suite on `release/*` PRs and tags, and consider running proofs touched by changed `src/` files on regular PRs.
