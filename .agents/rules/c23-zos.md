---
trigger: glob
globs: "*.c, *.h"
description: "C23, IBM Open XL 2.2, memory-safety, formatting, and z/OS dual-encoding/tagging rules."
---

# C23 & z/OS Engineering Rules (digest of STANDARDS.md sections 1-5)

## Language & Compiler Floor
- Pure C23 (`-std=c23`) targeting IBM Open XL C/C++ 2.2 (Clang 21.1.1) + z/OS LE headers; classic `xlc` is forbidden.
- Zero warnings under `-Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wconversion -Wpedantic` and `make tidy` (clean ratchet: zero new findings).
- **Use**: `nullptr` (never `NULL`; `typeof(nullptr)` if `nullptr_t` needed), `= {}` empty brace zero-init, `static constexpr` scalars, fixed-underlying-type `enum : T` on every named/anonymous enum, `[[noreturn]]`/`[[nodiscard]]`/`[[fallthrough]]`/`[[maybe_unused]]` (load-bearing only), `static_assert`, `alignas`/`alignof`, `0b` binary literals & `'` digit separators, `#elifdef`/`#elifndef`, `__has_include`, `__VA_OPT__` (never `, ##__VA_ARGS__`), `typeof`/`typeof_unqual`, explicit `(void)` prototypes, qualifier-preserving `strchr`/`memchr`/`strstr`, `@`/`$`/`` ` `` in comments.
- **Checked integer math**: Use `ckd_add`/`ckd_sub`/`ckd_mul` (`<stdckdint.h>` on Linux via `#if !defined(__MVS__) && !defined(__CPROVER__) && __has_include(<stdckdint.h>)`; `__builtin_*_overflow` fallback on `__MVS__` and `__CPROVER__`).
- **`auto` restriction**: **Forbid `auto`** for ordinary locals, sizes, offsets, arithmetic, and pointers; permit `auto` **only** inside type-generic macros for once-evaluated temporaries.
- **Constrained**: `static constexpr` structs allowed for tables, but never index/member-access them in ICEs/`static_assert` (`-Wgnu-folding-constant`). `#embed` only for ISO8859-1 assets outside CBMC, pinned by `static_assert`. `_BitInt(N)` internal math only (never MVS/ABI structs). N3037 tag compat only inside generic container macros.
- **Do NOT use on z/OS**: `static constexpr char[]` (use `static const char[]`), stack VLAs, `<stdbit.h>` / `__builtin_stdc_*`, `unreachable()` in `<stddef.h>` (use `UNREACHABLE()`), `memset_explicit()`, storage classes on compound literals `(static const T){...}`, `%wN`/`%wfN` (or unverified `%b`), 1-arg `va_start(ap)` / nameless `void f(...)`, unparenthesized compound literals in `assert(...)`, `char8_t` in `<uchar.h>`, `<threads.h>`, `[[unsequenced]]`/`[[reproducible]]`.

## Types, Naming & Style
- Symmetrical typedefs: `typedef struct name { ... } name;` and `typedef enum name : uint8_t { ... } name;`; reference bare `name` (never `struct name`). Prevent typedef/identifier collisions.
- `snake_case` for types/functions/vars/members/local constants; `UPPER_CASE` for macros, enum constants, header guards, and MVS-constant `constexpr`.
- `.clang-format`: 4 spaces, 80 cols, attached braces, no single-line functions/`if`, `SortIncludes: false`.
- Doxygen `/** @brief ... */` on definitions only (do not duplicate on header prototypes). Comment the *why*, offsets, and invariants--not the syntax.

## Memory Safety & z/OS Platform
- Zero UB; banned: `strcpy`, `strcat`, `sprintf`, `vsprintf`, `gets`.
- Prefer stack/fixed buffers and chunked bump arenas over scattered `malloc`/`free`. Bound recursion. New/changed parsers of untrusted input require a `libFuzzer` target (10 min ASan+UBSan before release) or a separate written review.
- Dual encoding: no `0x80`-`0xFF` control markers; use `<ctype.h>` (EBCDIC letters are non-contiguous); use character literals `'a'`, not ASCII hex.
- File tagging: tag files the program creates ISO8859-1 (CCSID 819) via `setccsid()`/`__fchattr()` double-guarded with `#ifdef __MVS__` and `#if (__CHARSET_LIB == 1)` (zash uses deferred tags per `docs/tagging.md`). **Never retag or reconvert inherited stdio or terminals.**
- MVS control blocks: read via `memcpy` into locals (never raw casts); big-endian decode; state `alignas` and pin every read field/size with `static_assert(offsetof(...))` / `sizeof` / `alignof`. No `#pragma pack` in shared headers.
