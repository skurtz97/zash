# Interactive: bracketed-paste disable precedes newline and queued PTY lines
# skip the line editor so Zowe CLI sees command markers and output cleanly.
command -v python3 >/dev/null 2>&1 || exit 77

TSH="$TSH" python3 - <<'PY'
import os, pty, select, sys, time

tsh = os.environ["TSH"]
payload = (
    b"export PS1='$ '\n"
    b"echo @@START OF COMMAND@@\n"
    b"echo hello\n"
    b"exit $?\n"
)

def read_until(fd, needle, timeout=5.0):
    buf = bytearray()
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        r, _, _ = select.select([fd], [], [], max(0.0, deadline - time.monotonic()))
        if not r:
            break
        try:
            chunk = os.read(fd, 4096)
        except OSError:
            break
        if not chunk:
            break
        buf.extend(chunk)
        if needle is not None and needle in buf:
            break
    return bytes(buf)

def reap(pid, fd):
    os.close(fd)
    _, status = os.waitpid(pid, 0)
    return os.waitstatus_to_exitcode(status)

def spawn():
    pid, fd = pty.fork()
    if pid == 0:
        os.environ["TERM"] = "vt100"
        os.environ["ENV"] = ""
        os.environ["PS1"] = "$ "
        os.environ["HISTFILE"] = ""
        os.execv(tsh, [tsh, "-i"])
    return pid, fd

# 1. Interactive line editing emits ESC[?2004l before the newline.
pid, fd = spawn()
init = read_until(fd, b"\x1b[?2004h")
assert b"\x1b[?2004h" in init, f"missing 2004h in {init!r}"
os.write(fd, b"echo typed\r")
out = read_until(fd, b"\x1b[?2004h").replace(b"\r\n", b"\n")
assert b"\x1b[?2004l\ntyped\n" in out, f"unexpected order in {out!r}"
assert b"\n\x1b[?2004l" not in out, f"2004l after newline in {out!r}"
os.write(fd, b"exit\r")
read_until(fd, None)
assert reap(pid, fd) == 0
print("typed: ok")

# 2. Pre-queued Zowe payload skips the line editor cleanly.
pid, fd = spawn()
os.write(fd, payload)
out = read_until(fd, None).replace(b"\r\n", b"\n")
assert reap(pid, fd) == 0
assert b"\x1b[?2004" not in out, f"unexpected 2004 in pre-queued {out!r}"
assert b"@@START OF COMMAND@@\n" in out, f"missing marker in {out!r}"
assert b"hello\n" in out, f"missing output in {out!r}"
print("prequeued: ok")

# 3. Post-prompt Zowe payload keeps marker and output clean of ESC[?2004.
pid, fd = spawn()
init = read_until(fd, b"\x1b[?2004h")
assert b"\x1b[?2004h" in init, f"missing 2004h in {init!r}"
os.write(fd, payload)
out = read_until(fd, None).replace(b"\r\n", b"\n")
assert reap(pid, fd) == 0
assert b"\n\x1b[?2004l" not in out, f"2004l after newline in {out!r}"
assert (
    b"\n@@START OF COMMAND@@\n" in out or b"\n$ @@START OF COMMAND@@\n" in out
), f"missing clean marker in {out!r}"
assert b"\nhello\n" in out or b"$ hello\n" in out, f"missing clean output in {out!r}"
print("postprompt: ok")
PY
