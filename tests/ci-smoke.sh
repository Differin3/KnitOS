#!/usr/bin/env bash
# ci-smoke.sh — headless end-to-end smoke test for CI.
#
# Boots KnitOS in QEMU with the serial console on stdio, logs in over the
# serial console, then checks:
#   * shell commands (version/help/ls) and the in-guest autotests (vga, fs),
#   * the uid permission boundary: `runelf sectest` (ring3 -> ring0 checks),
#     `login demo` + root-only commands must be denied,
#   * password verification (PBKDF2) rejects a wrong password.
#
# Requirements: qemu-system-i386, python3. Needs myos.iso (or builds it).
#   tests/ci-smoke.sh              # build + run
#   tests/ci-smoke.sh --skip-build # ISO already built
#
# A fresh disk image is used, so the run exercises first-boot filesystem/account
# creation. Serial log: logs/ci-smoke-serial.log.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

SKIP_BUILD=0
if [[ "${1:-}" == "--skip-build" ]]; then
  SKIP_BUILD=1
fi

if [[ $SKIP_BUILD -eq 0 ]]; then
  make -j"$(nproc)"
fi
[[ -s myos.iso ]] || { echo "[FAIL] myos.iso missing (run make first)" >&2; exit 1; }

LOG_DIR="$ROOT/logs"
mkdir -p "$LOG_DIR"
IMG="$LOG_DIR/ci-smoke.img"
rm -f "$IMG"
dd if=/dev/zero of="$IMG" bs=1M count=64 status=none
trap 'rm -f "$IMG"' EXIT

QEMU="${QEMU:-qemu-system-i386}"
python3 -u - "$ROOT" "$IMG" "$LOG_DIR" "$QEMU" <<'PY'
import os
import selectors
import subprocess
import sys
import time
import codecs

root, img, logdir, qemu_bin = sys.argv[1:5]

cmd = [
    qemu_bin,
    "-cdrom", os.path.join(root, "myos.iso"),
    "-m", os.environ.get("MEM_MB", "128"),
    "-display", "none",
    "-monitor", "none",
    "-serial", "stdio",           # kernel COM1 <-> our stdin/stdout
    "-drive", "file=%s,if=none,format=raw,id=disk0" % img,
    "-device", "ich9-ahci,id=ahci0",
    "-device", "ide-hd,drive=disk0,bus=ahci0.0",
    "-netdev", "user,id=net0",
    "-device", "virtio-net-pci,netdev=net0",
    "-no-reboot",
]

try:
    proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, bufsize=0)
except OSError as e:
    print("[FAIL] cannot start %s: %s" % (qemu_bin, e))
    sys.exit(1)

sel = selectors.DefaultSelector()
sel.register(proc.stdout, selectors.EVENT_READ)
buf = []
# Decode incrementally: UTF-8 sequences may be split across read() chunks.
utf8_decoder = codecs.getincrementaldecoder("utf-8")("replace")


def pump(seconds=0.2):
    end = time.time() + seconds
    while True:
        left = end - time.time()
        if left <= 0:
            return
        for key, _ in sel.select(min(left, 0.2)):
            try:
                data = os.read(key.fileobj.fileno(), 4096)
            except OSError:
                return
            if not data:
                return
            buf.append(utf8_decoder.decode(data))


def text():
    return "".join(buf)


def mark():
    return len(text())


def wait_from(m, needle, timeout):
    t0 = time.time()
    while time.time() - t0 < timeout:
        pump(0.2)
        if needle in text()[m:]:
            return True
    print("  timeout waiting for %r" % needle)
    return False


def send(line, expect=None, timeout=60):
    m = mark()
    try:
        proc.stdin.write(line.encode())
        proc.stdin.flush()
    except OSError:
        return False
    if expect is None:
        return True
    return wait_from(m, expect, timeout)


failures = []


def check(line, expect, timeout, label):
    ok = send(line, expect, timeout)
    print(("  [PASS] " if ok else "  [FAIL] ") + label, flush=True)
    if not ok:
        failures.append(label)
    return ok


def fail_and_show(msg):
    print("[FAIL] " + msg)
    print("---- serial tail ----")
    print(text()[-2000:])
    sys.exit(1)


def main():
    # Serial is on stdio, so no boot output is lost while we read: just wait
    # for the prompt. (Do not poke the UART with empty lines while booting —
    # the small RX FIFO would overflow and the login line could be dropped.)
    print("== waiting for login prompt")
    if not wait_from(0, "KnitOS login:", 180):
        fail_and_show("boot: no login prompt")
    print("  [PASS] boot + login prompt")

    t0 = time.time()
    if not send("root\n", "Password:", 30):
        fail_and_show("login: no password prompt")
    if not send("\n", "root > ", 60):
        fail_and_show("login: root shell prompt not reached")
    print("  [PASS] root login (%.1fs)" % (time.time() - t0))

    if not check("log info\n", "Log: info", 30, "serial log level -> info"):
        fail_and_show("cannot enable info logging")

    # ---- shell basics ----
    check("version\n", "KnitOS", 30, "shell: version")
    check("help\n", "Команды", 30, "shell: help")
    check("ls /\n", "etc", 30, "shell: ls /")
    # Local console line editor works on whole UTF-8 code points.
    check("versionП\x7f\n", "KnitOS", 30, "UTF-8 backspace deletes whole character")
    check("versionП\x1b[D\x1b[3~\n", "KnitOS", 30, "UTF-8 left/delete in line editor")

    # ---- in-guest autotests ----
    check("autotest vga\n", "[AUTOTEST] vga ok", 60, "autotest vga")
    check("autotest keyboard\n", "[AUTOTEST] keyboard ok", 60, "autotest keyboard")
    check("autotest fs\n", "[AUTOTEST] fs ok", 180, "autotest fs")

    # ---- privilege boundary from ring3 (SYS_KCMD / SYS_KILL / ioctl / mmap) ----
    ok = send("runelf sectest\n", "sectest: ALL OK", 180)
    if not ok:
        body = text()[mark() - 4000 if mark() > 4000 else 0:]
        if "sectest: FAILED" in body:
            for ln in body.splitlines():
                if ln.startswith("sectest:"):
                    print("    " + ln.strip())
    print(("  [PASS] " if ok else "  [FAIL] ") + "runelf sectest (uid 1000 checks)")
    if not ok:
        failures.append("sectest")

    # ---- uid boundary through the kernel shell ----
    if not send("login demo\n", "Password:", 30):
        fail_and_show("login demo: no password prompt")
    t0 = time.time()
    if not check("demo\n", "demo > ", 240, "login demo (PBKDF2)"):
        fail_and_show("login demo failed")
    print("  [PASS] demo password accepted (%.1fs)" % (time.time() - t0))
    check("whoami\n", "demo", 30, "whoami == demo")
    check("useradd evil 2222\n", "permission denied", 60, "useradd denied for demo")
    check("userdel root\n", "permission denied", 60, "userdel denied for demo")
    check("chown 1000 /etc\n", "chown failed", 60, "chown denied for demo")

    # ---- wrong password must be rejected ----
    if send("login demo\n", "Password:", 30):
        check("wrong-password\n", "incorrect password", 60, "wrong password rejected")
    else:
        failures.append("relogin prompt")
        print("  [FAIL] relogin prompt")

    if failures:
        print("[FAIL] %d check(s) failed: %s" % (len(failures), ", ".join(failures)))
        return 1
    print("[PASS] ci-smoke: all checks passed")
    return 0


rc = 1
try:
    rc = main()
finally:
    try:
        with open(os.path.join(logdir, "ci-smoke-serial.log"), "w", encoding="utf-8") as f:
            f.write(text())
    except OSError:
        pass
    try:
        proc.terminate()
        proc.wait(timeout=5)
    except Exception:
        proc.kill()
sys.exit(rc)
PY

echo "[PASS] ci-smoke overall"
