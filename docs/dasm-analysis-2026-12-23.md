# z/OS z15 Disassembly Analysis (2026-12-23)

Intense analysis of the real IBM z/OS 3.1 (`cbt`) build of `zash` at commit
`d16fb80` compiled with IBM Open XL C/C++ 2.2 (`-m64 -march=z15 -mtune=z15
-mzos-target=zosv3r1 -mvx -mzvector -fzvector -fvectorize -fslp-vectorize -O3`).

Raw artifacts kept locally (gitignored) in `build/dasm/`:
- `zash.s` (163,207 lines, 13 MB) -- ASMDASM disassembly of `C_CODE64` (`$PRIV000010`)
- `zash.lst` (193,293 lines, 23 MB) -- full listing with hex offsets/object code
- `zash.map` (804 lines, 96 KB) -- binder load map
- `zash_os31.s` (96 lines) and `zash_os31.lst` (1,266 lines) -- AMODE 31 thunk `ZASHOS31`

## 1. Verification Results on `cbt`

- `lua build.lua` -- clean build, zero warnings; `zos_os31.s` assembled with
  "No Statements Flagged".
- `lua build.lua check` -- **301 passed, 2 skipped, 0 failed**.
- `./build/helpers/simd-test` --
  `PASS (backend=zos-z15 ZVEC=1 Z15=1 Z16=0 Z17=0 X86V2=0 X86V3=0)`.
- `lua build.lua zos-thunkcheck` --
  `PASS save chain terminated, SAVSTACK set around the call`.
- `lua build.lua zos-dasmcheck` (executed by `./zash`) --
  `dasm-check: vec=9892 srst=1 clst=0 post_z15=0`.

## 2. Binary Size and Section Layout (`zash.map`)

| Class / Section | Size (hex) | Size (bytes) | Notes |
| --- | --- | --- | --- |
| `C_CODE64` (`$PRIV000010`) | `0xAF8F7` | 719,095 | All C code + constant pools (467 `STMG R6,...` functions) |
| `C_WSA64` | `0xABEC` | 44,012 | Writable static area |
| `B_TEXT` (`ZASHOS31#C`) | `0x140` | 320 | AMODE 31 thunk (`ZASHOS31`), RMODE 31 |

Real code spans lines `1..152075` of `zash.s` (**139,948 instructions**);
lines `152076..163207` are constant/data pools.

## 3. What Went Right

1. **Zero real `SRST`, `SRSTU`, or `CLST` instructions in the entire executable.**
   The single `srst=1` flagged by `tools/dasm-check.sh` is a false positive in
   embedded data at `zash.s:129770`:
   ```asm
   129768: DC    H'0'
   129769: DC    H'0008'
   129770: SRSTU R0,R0
   129771: DC    H'0'
   129772: DC    H'0008'
   ```
   Every real string search/compare is now inline z15 vector code.

2. **Strong, strictly z15-compliant vector instruction mix.**
   - **9,872 vector instructions in real code (7.05% of all 139,948 instructions)**
     across 37 distinct vector opcodes (9,892 including 20 false hits in data).
   - **Zero post-z15 instructions** (`NNPA`, `VEVAL`, `VBPERM`, `VSTRSZ*`, etc.).
   - Key z15 vector counts:

   | Opcode | Count | Role |
   | --- | --- | --- |
   | `VLBB` | 3,070 | 4 KB page-safe vector load to block boundary |
   | `LCBB` | 3,045 | Load count to block boundary (non-vector companion) |
   | `VLGV` | 2,124 | Extract match index from vector register |
   | `VFENE` | 1,111 | `strcmp` / `strncmp` compare-not-equal-or-zero |
   | `VFAE` | 908 | `strlen` / `strchr` / `strcspn` / `pb_run` find-any-equal |
   | `VLL` | 567 | Variable-length tail load (`simd_copy`, `simd_memeq`, `zv_find`) |
   | `VGBM` | 437 | Vector zero/mask generation |
   | `VST` / `VL` | 287 / 272 | Vector stores/loads (includes 200 `VST` against `R4`) |
   | `VCEQ` | 274 | Byte equality (`simd_has_pair`, `simd_memeq`) |
   | `VREPI` | 201 | Splat immediate byte (`0`, `'0'`, `0x20`, etc.) |
   | `VSTL` | 70 | Variable-length store (`simd_copy`, `simd_fill`, `zv_ascii_case`) |
   | `VCVDG` / `VUPKZL` | 36 / 36 | z15 Vector Packed-Decimal write (`simd_write_decimal`) |
   | `VPKZR` / `VCVBG` | 29 / 29 | z15 Vector Packed-Decimal read (`simd_read_decimal`) |
   | `VSTRS` | 9 | z15 Vector String Search (`simd_memmem`, `simd_strstr`) |

3. **Hardware `TR` is preserved for EBCDIC/ASCII translation.**
   The `TR 0(256,Rx),0(Ry)` + `EXRL` + `TR 0(1,Rx),0(Ry)` pairs are from
   `mvs_to_ebcdic()` / `mvs_from_ebcdic()`. One `TR` translates 256 bytes in a
   single instruction, which is already optimal on z/Architecture.

4. **Low vector register spill pressure.**
   Across 467 functions, only 200 `VST` instructions target `R4` (the XPLINK-64
   stack pointer). Most functions have zero vector spills; the worst is
   `builtin_printf` (`0x09B780`) with 7 `VST` + 5 `VL` against `R4`.

5. **Clean, minimal `ZASHOS31` AMODE 31 thunk (`zash_os31.s`).**
   96 lines total, 320 bytes in `B_TEXT` (`RMODE 31`). Null / `>= 2 GB` guard,
   terminated 31-bit save-area back/forward chains, `CEELCA_SAVSTACK` saved
   before `LOAD` / `BASR R14,R15` and reloaded/cleared with `MVGHI` after,
   `LLGTR R13,R13` clears the dirty high half on return from AMODE 31.

6. **New lexer SIMD (`pb_run`, `read_single_quoted`) compiled cleanly.**
   `read_parts_to` (`0x08B240`, 19,312 B) shows `VLBB=19`, `LCBB=19`, `VLGV=18`,
   `VFAE=14`, `VFENE=5`, `VLL=4`, `VSTL=2`, with zero spills inside `pb_run`.

## 4. What Went Wrong / Where We Can Improve

### Top 15 Largest Functions in `C_CODE64`

| Offset | Size | Likely Function | `VLBB` | `EXRL` | `BASR 7,6` | `VST(R4)` / `VL(R4)` |
| --- | --- | --- | --- | --- | --- | --- |
| `0x07CD00` | 30,528 B | `interact_read` (line editor) | 93 | 24 | 73 | 3 / 4 |
| `0x02A340` | 28,944 B | `eval_node` / `var` dispatch | 46 | 26 | 12 | 0 / 0 |
| `0x08B240` | 19,312 B | `read_parts_to` (`parser.c`) | 20 | 2 | 19 | 4 / 4 |
| `0x021BC0` | 17,888 B | `interact.c` prompt/loop | 102 | 12 | 50 | 1 / 1 |
| `0x0657F0` | 14,880 B | `exec.c` (`_BPX_*` / spawn) | 171 | 3 | 34 | 4 / 1 |
| `0x017A60` | 11,216 B | `b_read` (`builtin.c`) | 21 | 4 | 42 | 6 / 5 |
| `0x028050` | 8,448 B | `main` | 51 | 3 | 63 | 0 / 0 |
| `0x0947B0` | 8,224 B | `parse_simple` (`parser.c`) | -- | -- | -- | -- |
| `0x007560` | 8,128 B | `builtin_typeset` / `autoload` | 60 | 2 | 16 | 4 / 4 |
| `0x0528A0` | 7,040 B | `sh_tmpfile` / `util.c` | 63 | 1 | 51 | 0 / 0 |
| `0x00C710` | 6,768 B | `builtin_complete` | 119 | 0 | 9 | 0 / 0 |
| `0x057E90` | 6,752 B | `pattern.c` (`in_class` unrolled) | 36 | 12 | 2 | 1 / 1 |
| `0x00ADB0` | 6,048 B | `b_cd` (`builtin.c`) | -- | -- | -- | -- |
| `0x05B900` | 5,936 B | `expand.c` / error path | -- | -- | -- | -- |
| `0x033930` | 5,632 B | `var.c` / env setup | 18 | 4 | 14 | 4 / 4 |

### Issue 1: Massive `VLBB`/`LCBB`/`VLGV` Inlining Bloat (~8,239 Instructions)

`VLBB` (3,070) + `LCBB` (3,045) + `VLGV` (2,124) = **8,239 instructions (~5.9% of
all code in the entire binary)**, heavily concentrated in cold/rarely-taken paths:
- `0x0657F0` (`exec.c` `_BPX_*`/spawn): **171 `VLBB`**, 72 `VFENE`, 30 `VFAE`.
- `0x00C710` (`builtin_complete`): **119 `VLBB`**, 60 `VFENE` (and 0 `VFAE`).
- `0x021BC0` (`interact.c`): **102 `VLBB`**.
- `0x07CD00` (`interact_read`): **93 `VLBB`**.
- line `4960`: **75 `VLBB`**.

Every `strcmp()`/`strncmp()` call against a non-constant or >2-byte string
inlines two `LCBB`, two `VLBB`, `VFENE`, and `VLGV` plus a loop -- even in
setup/error/completion code that runs once per command or once per tab press.
`streq()` in `src/shell.h` only special-cases compile-time literals of length
`<= 2` bytes.

**Fix:**
1. Extend `streq()` (or `STR_PREFIX`) for short compile-time literals up to 8
   bytes (`memcmp(a, lit, sizeof lit) == 0` when length fits in 1-2 GPR loads,
   Wait: guard page safety requires comparing byte-by-byte or checking via
   `simd_strncmp` with `NOINLINE` for cold paths).
2. Provide `NOINLINE` out-of-line `zv_strcmp_slow` / `zv_strncmp_slow` /
   `zv_strlen_slow` (or compile cold files like `complete.c` / `builtin_zos.c`
   with `ZASH_ZVEC_NO_OVERRIDE` or out-of-line wrappers) so cold comparisons
   don't duplicate 15-25 instructions at every call site while still avoiding
   `CELQLIB` DLL transitions (`BASR R7,R6`).

### Issue 2: `EXRL` + `CLC 0(256,R5),0(R3)` From `simd_memeq` Fallback

We caught **two** textbook examples in `zash.lst`:
- `0x057E90` (`pattern.c`, `in_class()`): **12 identical pairs** of
  `CLC 0(256,R5),0(R3)` + `EXRL R2,...` (one per unrolled POSIX class name:
  `alpha`, `digit`, ..., `xdigit`). Because `len` is runtime-unknown,
  Open XL kept the `else return memcmp(a, b, n) == 0;` branch of `simd_memeq`
  for all 12 unrolled iterations, even though no class name is longer than 6
  bytes!
- `0x02A340` (`eval_node`/`var`): **26 pairs** of `EXRL` + `CLC 0(256,R5),0(R3)`.
- Total `EXRL` count across real code: **325** (with `0x07CD00` line editor at
  24 `EXRL` + 38 `MVC`).

**Fix:**
- In `in_class()`, guard `if (len < 5 || len > 6) return false;` before the loop
  (Wait: `alnum`=5, `alpha`=5, `blank`=5, `cntrl`=5, `digit`=5, `graph`=5,
  `lower`=5, `print`=5, `punct`=5, `space`=5, `upper`=5, `xdigit`=6!). With
  `len == 5 || len == 6` known, Open XL eliminates all 12 `EXRL`/`CLC` loops
  and can compare `uint32_t` + `uint8_t`/`uint16_t` or a single `VLL`.
- Consider a `NOINLINE` cold fallback for `simd_memeq` when `n > 16`, or
  `simd_memeq_short` for callers whose invariant guarantees `n <= 16`.

### Issue 3: 2,429 `BASR R7,R6` Indirect / `CELQLIB` Calls

`BASR R7,R6` (XPLINK-64 indirect/DLL calls) appears **2,429 times** -- roughly
1.7% of all instructions. Highest sites:
- `0x07CD00` (`interact_read`): 73
- `0x028050` (`main`): 63
- `0x0528A0` (`sh_tmpfile`/util): 51
- `0x021BC0` (`interact.c`): 50
- `0x017A60` (`b_read`): 42
- `0x0657F0` (`exec.c`): 34
- line `92417`: 34

Some of these are legitimate libc/syscall calls (`open`, `stat`, `fork`,
`snprintf` on error paths, function pointers like `sh_warn` / `out_printf`).
Checking whether `VPKZR`/`VCVDG` inlined 29/36 times (18 functions for `VCVDG`,
22 for `VPKZR`) pushes `fmt_int`/`short_decimal` callers into bigger frames is
also worth measuring with `bench/run.sh` on `cbt`.

### Issue 4: Large Stack Frames

Four functions allocate frames over 4 KB:
- line `95765`: 8,608 B
- line `90734`: 8,544 B
- line `58706`: 6,400 B
- line `31045`: 4,480 B

These likely hold `char buf[PATH_MAX]` (4096 B) or `parser_state` on the stack.
Not a bug, but worth auditing if stack usage under deep recursion matters.

### Issue 5: `tools/dasm-check.sh` False Positive on Embedded Data

`dasm-check.sh` currently scans the entire `zash.s` file including constant
pools and data tables, which caused the 1 `SRSTU R0,R0` false positive at
`L129770` (surrounded by `DC H'0'` / `DC H'0008'`). Filtering to lines inside
real functions (or excluding lines bracketed by `DC` directives) will make
`MAX_SRST=0` enforceable!

### Issue 6: `scp` Encoding Note for `build/dasm/*`

Even though `tools/dasm.sh` converts `zash.s` to ISO8859-1 and tags it
`chtag -tc ISO8859-1`, fetching it with `scp` from `cbt` produced IBM-1047
bytes (`0x15` NL) on Linux. Converting `0x15 -> 0x25` then
`iconv -f IBM1047 -t ISO-8859-1` restores exact ASCII cleanly.

## 5. Prioritized Next Actions

1. **Tighten `in_class()` (`src/pattern.c`)** with `if (len < 5 || len > 6) return false;` to eliminate 12 `EXRL`/`CLC` loops in `0x057E90`.
2. **Outline cold `simd_strcmp`/`simd_strncmp`/`simd_strlen` calls** (or add `NOINLINE` internal helpers for non-hot code like `builtin_complete` and `_BPX_*` setup in `exec.c`) to cut several thousand `VLBB`/`LCBB`/`VLGV` instructions and shrink `C_CODE64` I-cache footprint.
3. **Add `simd_memeq_short` / cold fallback** to remove the 26 `EXRL`/`CLC` loops in `0x02A340`.
4. **Update `tools/dasm-check.sh`** to ignore `DC`-bracketed embedded data so `MAX_SRST=0` is strictly enforced.
5. **Measure `cbt` CPU benchmarks (`bench/run.sh`)** before and after the code-size/I-cache shrinkage (Issues 1-3) to verify real cycle improvements on z15/z16.

## 6. Before vs After Results (Commits `17b9dfa`, `59fdafc`, `a406883`)

Implemented actions 1-4:
- `17b9dfa` -- `in_class()` fast-reject (`if (len < 5 || len > 6) return false;`).
- `59fdafc` -- outlined cold `VLBB`/`LCBB` string-scan loops (`zv_strlen_loop`,
  `zv_strchr_loop`, `zv_strcspn_loop`, `zv_strspn_loop`, `zv_memchr_loop`,
  `zv_strcmp_loop`, `zv_strncmp_loop`) and `> 16` fallbacks (`zv_copy_long`,
  `zv_fill_long`, `zv_memeq_long`) in `src/zvector.h`, keeping the 1-byte
  checks, literal folding, `VLL`/`VSTL`, `VCEQ`, `VPKZR`/`VCVBG`,
  `VCVDG`/`VUPKZL`, and `zv_find` inline.
- `a406883` -- updated `tools/dasm-check.sh` to ignore `DC`-bracketed data and
  enforce `MAX_SRST=0`, `MAX_CLST=0`, `MIN_VEC=500`.

Verified on `cbt` (`a406883`):
- `lua build.lua` -- zero warnings; `zos_os31.s` clean.
- `lua build.lua check` -- **301 passed, 2 skipped, 0 failed**.
- `./build/helpers/simd-test` --
  `PASS (backend=zos-z15 ZVEC=1 Z15=1 Z16=0 Z17=0 X86V2=0 X86V3=0)`.
- `lua build.lua zos-thunkcheck` -- `PASS`.
- `lua build.lua zos-dasmcheck` -- `dasm-check: vec=2404 srst=0 clst=0 post_z15=0`.

| Metric | Before (`d16fb80`) | After (`a406883`) | Delta | % |
| --- | ---: | ---: | ---: | ---: |
| `C_CODE64` size (bytes) | 719,095 | 600,683 | -118,412 | -16.5% |
| Total instructions | 139,948 | 115,714 | -24,234 | -17.3% |
| `zash.s` lines | 163,207 | 139,904 | -23,303 | -14.3% |
| `vec` (real code) | 9,872 | 2,405 | -7,467 | -75.6% |
| `VLBB` | 3,060 | 60 | -3,000 | -98.0% |
| `LCBB` | 3,035 | 64 | -2,971 | -97.9% |
| `VLGV` | 2,119 | 176 | -1,943 | -91.7% |
| `VFENE` | 1,106 | 37 | -1,069 | -96.7% |
| `VFAE` | 908 | 35 | -873 | -96.1% |
| `VLL` | 567 | 565 | -2 | -0.4% |
| `VSTL` | 70 | 69 | -1 | -1.4% |
| `VCEQ` | 274 | 274 | 0 | 0.0% |
| `VSTRS` | 9 | 8 | -1 | -11.1% |
| `VPKZR` | 29 | 29 | 0 | 0.0% |
| `VCVDG` | 36 | 36 | 0 | 0.0% |
| `EXRL` | 325 | 226 | -99 | -30.5% |
| `CLC` | 83 | 14 | -69 | -83.1% |
| `MVC` | 900 | 830 | -70 | -7.8% |
| `VST` to `R4` (vector spills) | 200 | 156 | -44 | -22.0% |
| `BASR R7,R6` (`CELQLIB`/indirect) | 2,429 | 2,430 | +1 | 0.0% |
| `BRASL` (relative calls) | 2,058 | 2,921 | +863 | +41.9% |
| `SRST` / `CLST` / post-z15 | 0 real / 0 / 0 | 0 / 0 / 0 | 0 | strictly enforced |

Key takeaway: 118.4 KB (-16.5%) of redundant code, 69 `CLC` loops (-83.1%),
99 `EXRL` instructions (-30.5%), and 44 vector spills (-22.0%) were removed
with zero new `CELQLIB` DLL transitions, while all short-string/decimal vector
fast paths (`VLL`, `VSTL`, `VCEQ`, `VPKZR`, `VCVDG`) remained inline.
