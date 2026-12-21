---
trigger: glob
globs: "*.s"
description: "HLASM and XPLINK assembler integration rules (STANDARDS.md section 6)."
---

# HLASM & XPLINK Rules (digest of STANDARDS.md section 6)

- Leaf routines only (MVS macros without callable APIs or benchmarked instructions like `TRTE`/`CLST`). Every `.s` routine needs an equivalent C reference implementation for Linux verification.
- Mandatory `R0` through `R15` `EQU` block at the very bottom of the `.s` file, ending with `END`. Bare numeric registers (`LR 15,1`, `L 1,0(2)`) are forbidden; always use `R0`-`R15`.
- Define explicit `EQU` offsets for every field accessed from assembler, and mirror each one in C with `static_assert(offsetof(type, field) == N, "...")`.
- XPLINK read-only CSECTs: never write into local storage inside the CSECT (`0C4` abend). All dynamic work/save areas must be caller-supplied.
- Base register: use `BALR 12,0` and `USING *,12` (never `=A(csect_name)`, which resolves to a function descriptor under XPLINK).
- Register pairs in MVS macros must use doubled parentheses: `WKAREA=((R4),(R5))`.
- C declarations: `#pragma linkage(routine, OS)` and `__asm__("ENTRYNAME")` for uppercase HLASM entry points.
