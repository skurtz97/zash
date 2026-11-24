# Investigations

Probes behind the numbers in `bench/README.md`, and what they left
open.

Machine for everything here: the CBT z/OS system, z/OS 29.00, IBM Open
XL C/C++ 2.1 (clang 18.1.8), reached over SSH. Probes live in
`~/tmp/startup-probe` on that box while they are in use.

## 1. Is the 64-bit start-up cost the address mode or the C runtime?

The C runtime. A 64-bit address space costs nothing.

A `-m64` program that does nothing pays about 28 ms per start; the same
source at `-m32` pays about 1 ms. The open question was which part of
"64-bit" carries that cost: the address space, the loader, XPLINK, or
Language Environment.

### Method: take the C runtime out

Write the program in HLASM, so there is no LE, no XPLINK and no C
library at all: return code 0 in register 15, then `SVC 3` (EXIT).

```asm
TINY31   CSECT
TINY31   AMODE 31
TINY31   RMODE 31
         SR    15,15              return code 0
         SVC   3                  EXIT
         END   TINY31
```

`tiny64.s` is the same file with `AMODE 64`, `RMODE 64` and `END TINY64`.
Both assemble and link with the stock tools, and `file` confirms the
result:

```sh
as -o tiny31.o tiny31.s && ld -o tiny31 tiny31.o
as -o tiny64.o tiny64.s && ld -o tiny64 tiny64.o
file tiny31 tiny64        # amode=31 / amode=64
```

The C side is the smallest possible program, built at each width:

```sh
echo 'int main(void) { return 0; }' > tiny.c
ibm-clang -O2 -m32  -o c32  tiny.c
ibm-clang -O2 -m32n -o c32n tiny.c
ibm-clang -O2 -m64  -o c64  tiny.c
```

Measured with 100 starts each in a `/bin/sh` loop, three rounds, the
whole loop timed. `/bin/sh` is AMODE 31, so its own fork adds a constant
0.1 ms to every row and cancels out:

```sh
for p in tiny31 tiny64 c32 c32n c64; do
  time sh -c "i=0; while [ \$i -lt 100 ]; do ./$p; i=\$((i+1)); done"
done
```

### Result

| program | AMODE | run-time | per start |
| --- | --- | --- | --- |
| `tiny31` (HLASM) | 31 | none | 0.8 ms |
| `tiny64` (HLASM) | 64 | none | 0.8 ms |
| `c32` (`-m32`) | 31 | LE, XPLINK | 2.0 ms |
| `c32n` (`-m32n`) | 31 | LE, non-XPLINK | 2.0 ms |
| `c64` (`-m64`) | 64 | LE, XPLINK | 29.4 ms |

Three rounds, same numbers to 0.01 s each time.

### What it shows

- `tiny64` is RMODE 64, loads above the bar and starts in 0.8 ms, so
  the 64-bit address space and the loader that maps it are free.
- The 28 ms arrives with LE at 64 bits and only with it; at 31 bits LE
  costs about 1 ms over bare metal.
- XPLINK does not enter into it: `-m32` and `-m32n` start at the same
  speed.
- So the fix for zash was to stop using the 64-bit C run-time, not to
  stop using 64-bit addressing.

Earlier notes drew two conclusions from the 32-bit rows alone: that the
cost was "not C code", and that "only the 64-bit address space is
slow". Neither holds. The address space is free and the C run-time is
the whole cost.

### Not settled

- The 4 ms `fork()`. No assembler `fork()` probe has been written, so
  the fork penalty is attributed to LE by inference (a fixed cost that
  appears only in 64-bit children), not by measurement. `BPX1FRK` is
  callable from HLASM at either AMODE; that is the next probe.
- Where inside LE the 28 ms goes. `RPTOPTS`/`RPTSTG` show nothing
  tunable and `HEAP64`/`STACK64` move nothing, but DLL load has not been
  separated from enclave creation.
- Why 31-bit LE costs 1 ms. Assumed to be the same enclave work at
  smaller sizes; not measured separately.

Absolute figures drift between sessions and machines (the 32-bit C rows
read 1.0 to 1.1 ms in an earlier run, 2.0 ms here); only comparisons
made in one run are worth quoting.
