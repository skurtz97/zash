#!/usr/bin/env python3
"""Prove properties of small functions with ESBMC, for every input up to a size.

Usage:
    python3 formal/run.py [-j N] [--list] [NAME...]

Environment:
    ESBMC        Path to the esbmc binary (default: esbmc)
    SOLVER       SMT solver name (default: bitwuzla)
    PROOF_LIMIT  Per-pass timeout in seconds (default: 300)

A proof is a function check_NAME in formal/FILE.c.  It is run twice:
  1. With ESBMC's checks for undefined behaviour (--overflow-check and
     --ub-shift-check).  A loop that needs more rounds than its bound fails
     the proof via ESBMC's unwinding assertions.
  2. With -DZASH_REACH --multi-property --no-standard-checks, verifying that
     every REACH() mark in the proof is actually reachable.
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from dataclasses import dataclass

# strchr() is mostly used on a constant set, longer than what is proved.
STRCHR = "strchr:0:66"
ZOS_FLAGS = (
    "-Itests/tools/zos-shim",
    "--include-file",
    "tests/tools/zos-shim/zos_shim.h",
)
BASE_OPTIONS = (
    "--std",
    "c23",
    "-D_XOPEN_SOURCE=700",
    "-D_DEFAULT_SOURCE",
    "-Isrc",
    "--quiet",
)
UB_CHECKS = ("--overflow-check", "--ub-shift-check")
REACH_OPTS = (
    "-DZASH_REACH",
    "--multi-property",
    "--no-standard-checks",
    "--no-unwinding-assertions",
)


@dataclass(frozen=True)
class Proof:
    """Declarative specification for one ESBMC proof."""

    source: str
    name: str
    unwind: int
    loops: str = STRCHR
    flags: tuple[str, ...] = ()


def group(
    source: str,
    unwind: int,
    *names: str,
    loops: str = STRCHR,
    flags: tuple[str, ...] = (),
) -> list[Proof]:
    """Expand a shared (source, unwind, loops, flags) spec into Proof entries."""
    return [Proof(source, name, unwind, loops, flags) for name in names]


# The slow ones come first, so that none is left to run alone at the end.
PROOFS: list[Proof] = [
    *group("pattern", 5, "posset_add", "posset_remove", "posset_scan"),
    *group("history", 12, "hx_words"),
    *group("printf", 12, "out_escaped"),
    *group(
        "sys_posix",
        18,
        "add_fd_actions",
        loops=f"{STRCHR},add_fd_actions:1:18",
    ),
    *group("var", 66, "fmt_int_base"),
    *group("pattern", 8, "find_extglob_end"),
    *group(
        "builtin",
        5,
        "umask_roundtrip",
        loops=(
            "builtin.c@parse_symbolic_umask:0:2,"
            "builtin.c@parse_symbolic_umask:1:4,"
            "builtin.c@parse_symbolic_umask:2:2,"
            "builtin.c@parse_symbolic_umask:3:4"
        ),
    ),
    *group(
        "builtin",
        6,
        "umask_symbolic",
        loops=(
            "builtin.c@parse_symbolic_umask:0:5,"
            "builtin.c@parse_symbolic_umask:1:5,"
            "builtin.c@parse_symbolic_umask:2:5,"
            "builtin.c@parse_symbolic_umask:3:4"
        ),
    ),
    *group("util", 14, "out_quote_trace", "out_quote"),
    *group("util", 8, "next_opt"),
    *group("util", 5, "strbuf", "arena_release"),
    *group("arith", 25, "scan_decimal"),
    *group("arith", 10, "scan_base"),
    *group("util", 5, "sb_reserve", "arena_grow", "arena_alloc", "arena_grow_empty"),
    *group("util", 24, "checked_math", "fmt_int", "is_name"),
    *group("arith", 65, "power"),
    *group("arith", 2, "operators"),
    *group("interact", 34, "esc_seq"),
    *group("pattern", 14, "in_class"),
    *group("pattern", 8, "match_bracket"),
    *group("pattern", 12, "has_meta"),
    *group("pattern", 10, "has_extglob", loops=f"{STRCHR},__memchr_impl:0:10"),
    *group("vector", 17, "vec_find_set16"),
    *group("vector", 8, "vec_find", "vec_has_pair", "vec_memeq_case", "vec_memmem"),
    *group("parser", 8, "read_escape_digits", "read_ansi_quoted"),
    *group("parser", 10, "new_param"),
    *group("parser", 17, "cond_ops"),
    *group("expand", 8, "find_first_last", "trim_literal", "substr_bounds"),
    *group("printf", 12, "read_number"),
    *group("printf", 25, "put_int_bits", "put_int_dec"),
    *group("var", 14, "fit_value"),
    *group("trap", 32, "signal_lookup"),
    *group(
        "edit",
        16,
        "edit_swap_words",
        "edit_case",
        "edit_move",
        "edit_insert",
        "edit_limit",
        "edit_yank",
        "edit_erase",
        "edit_delete",
        "edit_kill_end",
        "edit_kill_start",
        "edit_kill_word",
        "edit_kill_next",
        "edit_blanks",
        "edit_swap_chars",
        "edit_last_word",
        "edit_history",
    ),
    *group("mvsfmt", 16, "mvs_split", "mvs_name", "rmon_decode", "pgth_decode"),
    *group("mvsfmt", 18, "csrsi_decode"),
    *group("mvsfmt", 46, "csi_parse", "csi_long", loops=f"{STRCHR},csi_parse:0:3"),
    *group(
        "mvsfmt",
        11,
        "pds_block_end",
        "pds_block",
        "tiot_parse",
        loops=f"{STRCHR},tiot_parse:0:4,pds_parse_block:0:7",
    ),
    *group("sys_zos", 26, "le_size", flags=ZOS_FLAGS),
    *group(
        "sys_zos",
        15,
        "runopts_stack64",
        loops=(
            "strchr:0:6,__memchr_impl:0:6,"
            "sys_zos.c@le_size:0:6,sys_zos.c@runopts_stack64:0:10"
        ),
        flags=ZOS_FLAGS,
    ),
    *group("sys_zos", 20, "open_parent_dir", "mvs_path_plausible", flags=ZOS_FLAGS),
]

_PRINT_LOCK = threading.Lock()
_RE_VERIF_OK = re.compile(r"^VERIFICATION SUCCESSFUL", re.MULTILINE)
_RE_VERIF_FAIL = re.compile(r"^VERIFICATION FAILED", re.MULTILINE)
_RE_VERIF_ANY = re.compile(r"^VERIFICATION", re.MULTILINE)
_RE_REACH_PASSED = re.compile(r".*PASSED.*(reach: .*)")
_RE_REACH_FAILED = re.compile(r"FAILED.*reach: ")


def check_esbmc(esbmc: str, solver: str) -> None:
    """Verify the esbmc binary is runnable and supports the requested solver."""
    try:
        proc = subprocess.run(
            [esbmc, "--list-solvers"],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            check=False,
        )
    except OSError as exc:
        print(f"run.py: cannot run {esbmc}: {exc}", file=sys.stderr)
        sys.exit(2)
    if proc.returncode != 0:
        print(f"run.py: cannot run {esbmc}", file=sys.stderr)
        sys.exit(2)
    avail = [
        line
        for line in proc.stdout.splitlines()
        if line.startswith("Available solvers")
    ]
    if not any(re.search(rf"\b{re.escape(solver)}\b", line) for line in avail):
        print(
            f"run.py: {esbmc} was built without the solver {solver} "
            "(SOLVER=z3 uses another)",
            file=sys.stderr,
        )
        sys.exit(2)


def run_esbmc(
    esbmc: str,
    solver: str,
    limit: int,
    proof: Proof,
    extra: tuple[str, ...],
) -> tuple[int | None, str]:
    """Run one ESBMC invocation; return (returncode or None on timeout, output)."""
    cmd = [
        esbmc,
        f"--{solver}",
        *BASE_OPTIONS,
        *proof.flags,
        *extra,
        "--unwind",
        str(proof.unwind),
        "--unwindsetname",
        proof.loops,
        "--function",
        f"check_{proof.name}",
        f"formal/{proof.source}.c",
    ]
    try:
        proc = subprocess.run(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            timeout=limit,
            check=False,
        )
        return proc.returncode, proc.stdout
    except subprocess.TimeoutExpired as exc:
        out = exc.stdout or ""
        if isinstance(out, bytes):
            out = out.decode("utf-8", errors="replace")
        return None, out


def format_failure(proof: Proof, limit: int, output: str) -> str:
    """Format a concise diagnostic for a failed Pass 1 verification."""
    lines = [f"FAIL {proof.source}/{proof.name}"]
    if _RE_VERIF_FAIL.search(output):
        raw = output.splitlines()
        picked: list[str] = []
        for idx, line in enumerate(raw):
            if line.startswith("Violated property"):
                picked.extend(raw[idx : idx + 5])
                if len(picked) >= 8:
                    break
        lines.extend(picked[:8])
    else:
        lines.append(
            f"    no answer in {limit} s, or not something ESBMC can read:"
        )
        err_lines = [
            line for line in output.splitlines() if "error" in line.lower()
        ]
        summary = err_lines[:4] if err_lines else output.splitlines()[-4:]
        lines.extend(summary[:4])
    return "\n".join(lines)


def prove_one(
    esbmc: str, solver: str, limit: int, proof: Proof
) -> tuple[bool, str]:
    """Run Pass 1 (safety/UB) and Pass 2 (REACH) for a single proof."""
    start = time.monotonic()
    rc, out = run_esbmc(esbmc, solver, limit, proof, UB_CHECKS)
    if rc != 0 or not _RE_VERIF_OK.search(out):
        return False, format_failure(proof, limit, out)

    _, reach_out = run_esbmc(esbmc, solver, limit, proof, REACH_OPTS)
    if not _RE_VERIF_ANY.search(reach_out):
        msg = (
            f"FAIL {proof.source}/{proof.name}: "
            f"no answer in {limit} s on whether it gets where it should"
        )
        return False, msg

    missed = [
        m.group(1)
        for line in reach_out.splitlines()
        if (m := _RE_REACH_PASSED.match(line))
    ]
    if missed or not _RE_REACH_FAILED.search(reach_out):
        msg = [f"FAIL {proof.source}/{proof.name}: it does not get where it should"]
        msg.extend(missed)
        return False, "\n".join(msg)

    elapsed = int(time.monotonic() - start)
    return True, f"ok   {proof.source}/{proof.name} ({elapsed} s)"


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Run ESBMC formal proofs for zash.",
    )
    parser.add_argument(
        "-j",
        "--jobs",
        type=int,
        default=1,
        help="number of proofs to run in parallel (default: 1)",
    )
    parser.add_argument(
        "--list",
        action="store_true",
        help="list registered proof names and exit",
    )
    parser.add_argument(
        "names",
        nargs="*",
        metavar="NAME",
        help="specific proof names to run (default: all)",
    )
    return parser.parse_args(argv)


def main(argv: list[str]) -> int:
    args = parse_args(argv)
    if args.list:
        for proof in PROOFS:
            print(proof.name)
        return 0

    if args.jobs < 1:
        print("run.py: -j must be >= 1", file=sys.stderr)
        return 2

    esbmc = os.environ.get("ESBMC", "esbmc")
    solver = os.environ.get("SOLVER", "bitwuzla")
    try:
        limit = int(os.environ.get("PROOF_LIMIT", "300"))
    except ValueError:
        print("run.py: PROOF_LIMIT must be an integer", file=sys.stderr)
        return 2

    check_esbmc(esbmc, solver)

    by_name = {p.name: p for p in PROOFS}
    if args.names:
        unknown = [n for n in args.names if n not in by_name]
        if unknown:
            print(
                f"run.py: no proof named {' '.join(unknown)}",
                file=sys.stderr,
            )
            return 2
        selected = [by_name[n] for n in args.names]
    else:
        selected = list(PROOFS)

    t0 = time.monotonic()
    failed = 0
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futs = [
            pool.submit(prove_one, esbmc, solver, limit, p) for p in selected
        ]
        for fut in as_completed(futs):
            ok, message = fut.result()
            with _PRINT_LOCK:
                print(message, flush=True)
            if not ok:
                failed += 1

    if not args.names:
        wall = int(time.monotonic() - t0)
        verdict = "all hold" if failed == 0 else "NOT all hold"
        print(f"proofs: {len(selected)}, {verdict} ({wall} s)", flush=True)

    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
