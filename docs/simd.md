# SIMD and Vectorization in zash

Summary of the vectorization work across IBM z/Architecture (z/OS) and x86-64 (Linux), where it currently stands, and where it can go next.

## 1. What Was Done

### Architecture and Backend Split

Vector operations live behind a single compile-time dispatch header, `src/vector.h`, which selects one of three backends:

| Backend | Header | Compile-time guard | Target flags (`build.lua`) | `ZASH_SIMD_BACKEND` |
|---|---|---|---|---|
| IBM z/Architecture | `src/zvector.h` | `defined(__MVS__) && defined(__VEC__)` | `-march=z15 -mtune=z15 -mvx -mzvector -fzvector -fvectorize -fslp-vectorize` | `zos-z15` (z15 minimum and ceiling; `ZASH_HAS_ZVEC_Z15`) |
| x86-64 (v2 / v3) | `src/x64vector.h` | `defined(__x86_64__) && defined(__SSE4_2__)` | `-m64 -march=x86-64-v3 -mtune=native` | `x86-64-v3` (AVX2) or `x86-64-v2` (SSE4.2) |
| Portable scalar | `src/vector.h` | Fallback (generic arches, ESBMC, `-march=x86-64`) | none | `scalar` |

All callers include `src/vector.h` (directly or via `src/shell.h`) and call the `simd_*` inline API. Nothing outside `src/zvector.h` or `src/x64vector.h` touches architecture intrinsics or inline assembler.

### Operations Implemented

1. **Multi-byte set searches** (used in field splitting, glob/pattern detection, `read` line scanning, and EBCDIC/ASCII newline detection):
   - `simd_find_any4` / `simd_has_any4` -- first byte matching any of 4 needles.
   - `simd_find_any8` -- first byte matching any of 8 needles (e.g., `src/pattern.c` scanning for `\ * ? [ + @ !`).
   - `simd_find_set16` -- first byte matching any of a 16-byte needle table (e.g., `src/expand.c` `pattern_chars[16]`).
   - `simd_has_pair` -- scans a buffer for presence of either of two bytes (e.g., `src/sys_zos.c` checking for EBCDIC NL `0x15` and ASCII LF `0x0a`).
   - On z/Architecture, `zv_find()` uses `VFAEB` (`vec_find_any_eq_idx`) in 16-byte chunks and finishes the tail (including short words under 16 bytes) with `VLL` (`vec_load_len`) instead of a scalar tail loop. `VLL` never reads past `n` and zero-pads the rest of the vector, with an index-bounds check so a `0x00` needle never false-matches padding.
   - On x86-64, `simd_find_any4` and `simd_has_pair` use 32-byte AVX2 loops (`_mm256_cmpeq_epi8` + `_mm256_movemask_epi8`) when `ZASH_HAS_X86_V3` is set, stepping down to 16-byte SSE4.2 (`_mm_cmpestri` / `_mm_cmpeq_epi8`) and a scalar tail. `simd_find_any8` and `simd_find_set16` use SSE4.2 `PCMPESTRI` (`_mm_cmpestri`).

2. **Short memory copy and fill** (`simd_copy`, `simd_fill`):
   - On z/OS, lengths `1..16` (which cover most shell words, variable names, and quote masks) execute in a single `VLL` + `VSTL` (`vec_load_len` / `vec_store_len`) for copy, or `vec_splats` + `VSTL` for fill (`src/expand.c` marking a word's quoted bytes in one store, `src/util.c` `sb_put`). Lengths `> 16` fall back to `memcpy`/`memset`.
   - On non-z/OS platforms, these inline directly to `memcpy`/`memset`.

3. **Standard C string primitives on z/OS** (`simd_strlen`, `simd_strchr`, `simd_strrchr`, `simd_strcspn`, `simd_strspn`, `simd_strpbrk`, `simd_strstr`, `simd_memchr`, `simd_memmem`, `simd_strcmp`, `simd_strncmp`):
   - On z/OS, `src/zvector.h` overrides `<string.h>` functions via C23 `_Generic` const-preserving macros (disabled with `ZASH_ZVEC_NO_OVERRIDE` in unit tests).
   - This eliminates `CELQLIB` DLL transitions (`BASR R7,R6`) and millicoded `SRST`/`CLST` loops in favor of inline z15+ vector string instructions:
     - `VLBB` (`vec_load_bndry`, 4 KB page-safe loads) + `LCBB` (`__lcbb`) to scan NUL-terminated strings safely right up to a page boundary without faulting.
     - `VFAEB` (`vec_find_any_eq_idx`, `vec_find_any_eq_or_0_idx`) for `strlen`, `strchr`, `strcspn`, `strspn`, `memchr`.
     - `VFENEB` (`vec_cmpne_or_0_idx`) for `strcmp` and `strncmp`, with a 1-byte early check in `simd_strcmp` because most unequal strings differ at byte 0.
     - z15 `VSTRS` (`vec_search_string_cc`, `vec_search_string_until_zero_cc`) for `memmem` and `strstr`.
     - Compile-time literal folding (`__builtin_constant_p(__builtin_strlen(s))`) in `simd_strlen`, and `#pragma clang loop unroll(disable)` (`ZASH_NO_UNROLL`) on unknown-length string loops to avoid I-cache bloat from 4x unrolling on short shell strings.
   - On x86-64 Linux, these delegate to glibc's IFUNC-dispatched AVX2/AVX-512 implementations rather than overriding `<string.h>`.

4. **z/Architecture Vector Packed-Decimal number conversion** (`simd_read_decimal`, `simd_write_decimal`):
   - After replacing `snprintf()` and `strtol()` on hot paths with zash's own `fmt_int()` and `short_decimal()`, z/OS builds use the z/Architecture Vector Packed-Decimal Facility (via inline assembler, since Open XL C/C++ exposes no builtins for these instructions) for decimal integers of 2 to 15 digits (`ZV_DIGITS = 15`):
     - **Read (`simd_read_decimal`):** `VLBB` loads up to 16 bytes safely to the page boundary; vector range check `(chunk - '0') > 9` finds the first non-digit; `VLLR` (`vec_load_len_r`) right-aligns the digits; `VPKZR` packs zoned ASCII digits to packed decimal; `VCVBG` converts packed decimal to a 64-bit signed binary integer in constant time.
     - **Write (`simd_write_decimal`):** `VCVDG` converts a 64-bit integer to packed decimal; `VUPKZL` unpacks to 16 zoned bytes; masking with `('0' | 0x0f)` converts the EBCDIC zone nibble to ASCII `'0'`; `vec_cmpne_idx` finds the first non-zero digit; `vec_xst` stores into the 24-byte buffer.
   - Single-digit numbers (`0..9`) keep a scalar fast path in C (faster than vector load-after-store forwarding latency). Values over 15 digits, negative inputs to `short_decimal`, or strings crossing a 4 KB page boundary fall back to the portable C implementations (`fmt_pairs`, `strtol`/`strtoimax`).

## 2. Where We Stand

### Coverage in the Codebase

`vector.h` is used across 11 source files (`src/builtin.c`, `src/exec.c`, `src/expand.c`, `src/input.c`, `src/parser.c`, `src/pattern.c`, `src/printf.c`, `src/shell.h`, `src/sys_zos.c`, `src/util.c`, `src/var.c`), plus transparent `<string.h>` overrides across the whole unity build on z/OS.

### Measured Impact (from commit history)

- **z/OS instruction mix (`d6eeaf5`):** z15+ build went from 846 to 12,481 vector instructions; millicoded `SRST`/`CLST` dropped from 325/213 to 1/0.
- **z/OS vector decimal (`6ecf33c`):** On a z16, constant-time ~5 ns read and ~4 ns write across 2..15 digits (vs 5-20 ns and 4-17 ns for scalar loops). End-to-end z/OS CPU reductions against the previous commit: `loop` -11%, `arithcmd` -8%, `functions` -5%, `testloop` -5%.
- **Linux x86-64-v3 (`d6eeaf5`):** Neutral on short-string `bench/run.sh` workloads; 81% faster field splitting on a 32 KB word.

### Verification and Testing

- `tests/tools/simd-test.c` (run automatically by `tests/zash/vector.sh` in `lua build.lua check` and `lua build.lua asan`) exhaustively tests every `simd_*` helper across alignments `0..15`, lengths `0..96`, match positions `0..len-1`, NUL-needle edge cases, and 4 KB `mprotect(PROT_NONE)` guard-page boundaries.
- On z/OS (`ZASH_HAS_ZVEC`), `simd-test` additionally verifies `simd_read_decimal` and `simd_write_decimal` against `snprintf("%jd")` for `-20000..20000`, powers of 10 up to $10^{15}$, every non-digit byte `1..255` at every position, leading zeros, and 4 KB page boundaries.
- ESBMC proofs in `formal/` compile with the scalar fallback (`vector.h` does not enable `__VEC__` or `__SSE4_2__` under ESBMC), keeping formal verification clean and architecture-independent.

### v0.8.6 Update: z15 Minimum/Ceiling, New Primitives, and Outlining

As of `v0.8.6` (2026-12-23), IBM z15 (`arch13`) is both the **minimum and ceiling**
z/Architecture target (`-march=z15 -mtune=z15`, `ZASH_HAS_ZVEC_Z15`). No
post-z15 (z16/z17-only) instructions are emitted.

- **Gating:** Vector Packed-Decimal helpers (`simd_read_decimal`,
  `simd_write_decimal`) are gated on `ZASH_HAS_ZVEC_Z15`, matching `VSTRS`.
- **New primitives:** `simd_find_set16_or_0`, `simd_memeq`, and
  `simd_ascii_upper` / `simd_ascii_lower` wired into `parser.c` (`pb_run`,
  `read_single_quoted`), `expand.c` (`worth_globbing`), `var.c`, `exec.c`,
  `arith.c`, `complete.c`, `mvsfmt.c`, and `pattern.c`.
- **Cold-path outlining (`ZASH_NOINLINE` in `src/zvector.h`):** Fast paths
  stay inline (1-byte checks, literal folding, `VLL`/`VSTL`, `VCEQ`,
  `VPKZR`/`VCVBG`, `VCVDG`/`VUPKZL`) while string-scan loops and `>16`-byte
  copy/fill/memeq fallbacks are outlined. Before/after ASMDASM comparison
  (`d16fb80` -> `a406883`, see `docs/dasm-analysis-2026-12-23.md`):
  - `C_CODE64`: `719,095 B` -> `600,683 B` (`-16.5%`, `-118.4 KB`)
  - Instructions: `139,948` -> `115,714` (`-17.3%`)
  - `VLBB`: `3,060` -> `60` (`-98.0%`); `LCBB`: `3,035` -> `64` (`-97.9%`)
  - `CLC`: `83` -> `14` (`-83.1%`); `EXRL`: `325` -> `226` (`-30.5%`)
  - `VST` spills to `R4`: `200` -> `156` (`-22.0%`)
- **Automated disassembly regression check:** `tools/dasm-check.sh` (run under
  `zash` via `lua build.lua zos-dasmcheck`) skips `DC`-bracketed data false
  positives and enforces `SRST=0`, `CLST=0`, and `post_z15=0`. Latest `v0.8.6`
  output: `dasm-check: vec=2404 srst=0 clst=0 post_z15=0`.

### Current Caveats

- `zvector.h` targets `-march=z15 -mtune=z15` as both minimum and ceiling in
  `build.lua`. Running on older hardware (z14 or earlier) is not supported for
  vectorized builds.
- `x64vector.h` does not accelerate `simd_find_any8` or `simd_find_set16` with
  AVX2 (it uses 16-byte SSE4.2 `PCMPESTRI`, which is still fast and avoids
  8-way AVX2 compare chains).

## 3. Where We Can Go From Here

### Completed in v0.8.6

- **Done:** Gate z15+ decimal instructions on `ZASH_HAS_ZVEC_Z15`.
- **Done:** Vectorize lexer word-body scanning (`pb_run`, `read_single_quoted`)
  and `worth_globbing()`.
- **Done:** ASCII case conversion (`simd_ascii_upper` / `simd_ascii_lower`) and
  short-string equality (`simd_memeq` with outlined `>16`-byte fallback).
- **Done:** Automated disassembly regression check (`lua build.lua zos-dasmcheck`).

### Remaining Opportunities

1. **x86-64 AVX2 nibble-LUT for `simd_find_set16` (`VPSHUFB`):**
   - If profiling on Linux ever shows `simd_find_set16` or lexer scanning as a
     bottleneck on long inputs, a 32-byte AVX2 `vpshufb` lookup table scans
     32 bytes per iteration instead of 16 bytes with `PCMPESTRI`.
2. **Audit remaining large non-recursive stack frames (`docs/dasm-analysis-2026-12-23.md`):**
   - MVS dataset read/write paths (`8,544 B`, `8,576 B`), `0x032050` (`6,400 B`),
     and `interact.c` prompt loop (`4,480 B`).
3. **Post-z15 hardware (deferred):**
   - z15 remains the hard ceiling unless the deployment baseline changes.
