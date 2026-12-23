#!/usr/bin/env bash
# install-smoke.sh — boot a disk installed by tools/mk-install-disk.sh.
#
# Checks that GRUB boots kernel/user.img from the boot partition, the kernel
# finds the MOS partition (MBR type 0x7F), formats it on first boot, and data
# written there survives a reboot.
#
#   tests/install-smoke.sh              # build install-disk + run
#   tests/install-smoke.sh --skip-build # use an existing dist/knitos-*-x86.img
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

QEMU="${QEMU:-qemu-system-i386}"
if [ "${1:-}" != "--skip-build" ]; then
    make -j"$(nproc)" install-disk >/dev/null
fi

IMG="$(ls -t dist/knitos-*-x86.img 2>/dev/null | head -1 || true)"
if [ -z "$IMG" ] || [ ! -s "$IMG" ]; then
    echo "[FAIL] install image missing (run make install-disk)" >&2
    exit 1
fi

python3 - "$IMG" "$QEMU" <<'PY'
import os
import select
import shutil
import subprocess
import sys
import tempfile
import time

img, qemu = sys.argv[1:3]
tmp = tempfile.mkdtemp(prefix="knit-install-")
work = os.path.join(tmp, "disk.img")
shutil.copyfile(img, work)

cmd = [
    qemu, "-m", "128", "-display", "none", "-monitor", "none",
    "-serial", "stdio", "-boot", "c",
    "-drive", "file=%s,if=none,format=raw,id=disk0" % work,
    "-device", "ich9-ahci,id=ahci0",
    "-device", "ide-hd,drive=disk0,bus=ahci0.0",
    "-netdev", "user,id=net0", "-device", "virtio-net-pci,netdev=net0",
    "-no-reboot",
]

def boot():
    p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT)
    os.set_blocking(p.stdout.fileno(), False)
    return p

def read_until(p, needle, timeout=30):
    buf = b""
    end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([p.stdout], [], [], 0.1)
        if r:
            try:
                d = os.read(p.stdout.fileno(), 8192)
            except BlockingIOError:
                d = b""
            if d:
                buf += d
            if needle in buf:
                return buf
        if p.poll() is not None:
            break
    return buf

def send(p, data):
    p.stdin.write(data)
    p.stdin.flush()

def login(p):
    out = read_until(p, b"KnitOS login:", 40)
    if b"KnitOS login:" not in out:
        return False, out
    send(p, b"root\n")
    out = read_until(p, b"Password:", 5)
    send(p, b"\n")
    out = read_until(p, b"root >", 5)
    return b"root >" in out, out

fail = False
try:
    p = boot()
    ok, out = login(p)
    if not ok:
        print("[FAIL] installed disk: no login prompt", out[-800:])
        p.kill()
        raise SystemExit(1)
    print("[PASS] installed disk boots from GRUB (no ISO)")

    send(p, b"write /install-persist.txt persists-ok\n")
    out = read_until(p, b"File created", 10)
    if b"File created" not in out:
        print("[FAIL] installed disk: write failed", out[-500:])
        p.kill()
        raise SystemExit(1)
    print("[PASS] first boot formatted MOS partition and accepted a file")

    send(p, b"cat /install-persist.txt\n")
    out = read_until(p, b"persists-ok", 5)
    if b"persists-ok" not in out:
        print("[FAIL] installed disk: readback failed", out[-500:])
        p.kill()
        raise SystemExit(1)

    send(p, b"reboot\n")
    out = read_until(p, b"yes/no", 5)
    if b"yes/no" in out:
        send(p, b"yes\n")
        read_until(p, b"Rebooting", 5)
        try:
            p.wait(timeout=15)
        except subprocess.TimeoutExpired:
            p.kill()
    if p.poll() is None:
        p.kill()
    time.sleep(1)

    p2 = boot()
    ok, out = login(p2)
    if not ok:
        print("[FAIL] installed disk: no login after reboot", out[-800:])
        p2.kill()
        raise SystemExit(1)
    send(p2, b"cat /install-persist.txt\n")
    out = read_until(p2, b"persists-ok", 5)
    p2.kill()
    if b"persists-ok" not in out:
        print("[FAIL] installed disk: data lost after reboot", out[-500:])
        raise SystemExit(1)
    print("[PASS] data written on installed MOS partition survives reboot")
finally:
    shutil.rmtree(tmp, ignore_errors=True)
print("[PASS] install-smoke: all checks passed")
PY
