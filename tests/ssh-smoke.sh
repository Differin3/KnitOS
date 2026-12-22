#!/usr/bin/env bash
# ssh-smoke.sh — end-to-end SSHv2 test for KnitOS in headless QEMU.
#
# Boots myos.iso with user-mode networking, provisions authorized_keys over
# the serial console, then checks with the host OpenSSH client:
#   * password auth (demo/demo), wrong password, empty root password rejected,
#   * publickey auth (ssh-ed25519) for demo and root,
#   * auth attempt limit,
#   * an interactive session survives > 60 s of idling,
#   * a >30 KB binary output (`cat /tmp/sh.elf`) arrives without loss (PTY
#     backpressure instead of dropped bytes),
#   * the host key is random and persisted across a reboot.
#
# Requirements: qemu-system-i386, python3, ssh, ssh-keygen.
#   tests/ssh-smoke.sh              # build + run
#   tests/ssh-smoke.sh --skip-build # ISO already built (user/sh.elf must match)
# Serial log: logs/ssh-smoke-serial.log.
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
IMG="$LOG_DIR/ssh-smoke.img"
rm -f "$IMG"
dd if=/dev/zero of="$IMG" bs=1M count=64 status=none
trap 'rm -f "$IMG"' EXIT

QEMU="${QEMU:-qemu-system-i386}"
python3 -u - "$ROOT" "$IMG" "$LOG_DIR" "$QEMU" <<'PY'
import os
import selectors
import shutil
import subprocess
import sys
import tempfile
import time

root, img, logdir, qemu_bin = sys.argv[1:5]
PORT = int(os.environ.get("SSH_TEST_PORT", "2222"))
TMP = tempfile.mkdtemp(prefix="knit-ssh-")

key_path = os.path.join(TMP, "id_ed25519")
subprocess.run(["ssh-keygen", "-t", "ed25519", "-N", "", "-q", "-f", key_path], check=True)
with open(key_path + ".pub", "r", encoding="utf-8") as f:
    pub_b64 = f.read().split()[1]
pub_line = "ssh-ed25519 " + pub_b64
sh_elf_size = os.path.getsize(os.path.join(root, "user", "sh.elf"))
with open(os.path.join(root, "user", "sh.elf"), "rb") as f:
    sh_elf = f.read()
sh_elf_out_len = len(sh_elf) + sh_elf.count(b"\n")

askpass_demo = os.path.join(TMP, "askpass-demo.sh")
askpass_wrong = os.path.join(TMP, "askpass-wrong.sh")
askpass_empty = os.path.join(TMP, "askpass-empty.sh")
for path, pw in ((askpass_demo, "demo"), (askpass_wrong, "definitely-wrong"), (askpass_empty, "")):
    with open(path, "w", encoding="utf-8") as f:
        f.write("#!/bin/sh\nprintf '%s\\n' '%s'\n" % (pw, pw))
    os.chmod(path, 0o755)

cmd = [
    qemu_bin,
    "-cdrom", os.path.join(root, "myos.iso"),
    "-m", "256",
    "-display", "none",
    "-monitor", "none",
    "-serial", "stdio",
    "-drive", "file=%s,if=none,format=raw,id=disk0" % img,
    "-device", "ich9-ahci,id=ahci0",
    "-device", "ide-hd,drive=disk0,bus=ahci0.0",
    "-netdev", "user,id=net0,hostfwd=tcp:127.0.0.1:%d-:22" % PORT,
    "-device", "virtio-net-pci,netdev=net0",
    "-no-reboot",
]

sel = selectors.DefaultSelector()
buf = []
proc = None


def pump(seconds=0.2):
    end = time.time() + seconds
    while True:
        left = end - time.time()
        if left <= 0:
            return
        for key, _ in sel.select(min(left, 0.2)):
            try:
                data = os.read(key.fileobj.fileno(), 16384)
            except OSError:
                return
            if not data:
                return
            buf.append(data.decode("utf-8", "replace"))


def text():
    return "".join(buf)


def wait_from(m, needle, timeout):
    t0 = time.time()
    while time.time() - t0 < timeout:
        pump(0.2)
        if needle in text()[m:]:
            return True
    return False


def start_qemu():
    p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, bufsize=0)
    sel.register(p.stdout, selectors.EVENT_READ)
    return p


def stop_qemu():
    global proc
    if proc is None:
        return
    try:
        proc.terminate()
        proc.wait(timeout=5)
    except Exception:
        try:
            proc.kill()
        except Exception:
            pass
    try:
        sel.unregister(proc.stdout)
    except Exception:
        pass
    proc = None


def boot_and_login():
    global proc
    proc = start_qemu()
    m = len(text())
    if not wait_from(m, "KnitOS login:", 120):
        raise RuntimeError("boot: no login prompt")
    m = len(text())
    send_serial("root\n")
    if not wait_from(m, "Password:", 30):
        raise RuntimeError("login: no password prompt")
    m = len(text())
    send_serial("\n")
    if not wait_from(m, "root > ", 60):
        raise RuntimeError("login: no shell prompt")


def send_serial(line):
    proc.stdin.write(line.encode())
    proc.stdin.flush()


def serial_cmd(line, expect, timeout=30, label=None):
    m = len(text())
    send_serial(line + "\n")
    ok = wait_from(m, expect, timeout)
    if not ok:
        print("  [FAIL] serial: %s (waiting for %r)" % (label or line, expect))
        print("---- serial tail ----")
        print(text()[-1500:])
        raise RuntimeError("serial command failed")
    print("  [PASS] serial: %s" % (label or line))
    return text()[m:]


def ssh_env(askpass=None):
    env = dict(os.environ)
    env["SSH_ASKPASS_REQUIRE"] = "force"
    if askpass:
        env["SSH_ASKPASS"] = askpass
    return env


def ssh_common():
    return [
        "ssh", "-p", str(PORT),
        "-o", "StrictHostKeyChecking=no",
        "-o", "UserKnownHostsFile=/dev/null",
        "-o", "LogLevel=ERROR",
        "-o", "ConnectTimeout=10",
    ]


def run_ssh(user, remote_cmd, askpass=None, extra=(), timeout=90):
    args = ssh_common() + list(extra) + ["%s@127.0.0.1" % user, remote_cmd]
    p = subprocess.Popen(args, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                         stderr=subprocess.PIPE, env=ssh_env(askpass))
    try:
        out, err = p.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        p.kill()
        out, err = p.communicate()
        return 124, out, err
    return p.returncode, out, err


failures = []


def check(label, ok, detail=""):
    print(("  [PASS] " if ok else "  [FAIL] ") + label + ((" — " + detail) if detail and not ok else ""))
    if not ok:
        failures.append(label)


def main():
    global proc
    print("== boot + serial root login")
    boot_and_login()
    print("  [PASS] boot + serial login")

    # The host key must exist, be 32 bytes and readable only by its owner
    # (mode 0600 = 384).  sshd creates it on first start.
    out = serial_cmd("ls -l /etc", "ssh_host_ed25519_key", label="host key file listed")
    check("host key is 32 bytes, mode 0600",
          "ssh_host_ed25519_key" in out and "mode=384" in out and "size=32" in out,
          out[-300:])

    print("== provision authorized_keys via serial console")
    serial_cmd("mkdir /root/.ssh", "Directory created", label="mkdir /root/.ssh")
    serial_cmd("mkdir /home/demo/.ssh", "Directory created", label="mkdir /home/demo/.ssh")
    serial_cmd("write /root/.ssh/authorized_keys " + pub_line, "File created", label="write root key")
    serial_cmd("write /home/demo/.ssh/authorized_keys " + pub_line, "File created", label="write demo key")

    # ---- password auth ----
    print("== password auth")
    rc, out, err = run_ssh("demo", "id", askpass=askpass_demo,
                           extra=["-o", "PreferredAuthentications=password",
                                  "-o", "PubkeyAuthentication=no",
                                  "-o", "NumberOfPasswordPrompts=1"])
    check("demo/demo password auth", rc == 0 and b"uid=1000(demo)" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    rc, out, err = run_ssh("demo", "id", askpass=askpass_wrong,
                           extra=["-o", "PreferredAuthentications=password",
                                  "-o", "PubkeyAuthentication=no",
                                  "-o", "NumberOfPasswordPrompts=1"])
    check("wrong password rejected", rc != 0 and b"uid=" not in out, "rc=%d" % rc)

    rc, out, err = run_ssh("root", "id", askpass=askpass_empty,
                           extra=["-o", "PreferredAuthentications=password",
                                  "-o", "PubkeyAuthentication=no",
                                  "-o", "NumberOfPasswordPrompts=1"])
    check("empty root password rejected over SSH", rc != 0, "rc=%d" % rc)

    # ---- publickey auth ----
    print("== publickey auth")
    keyopts = ["-i", key_path, "-o", "IdentitiesOnly=yes",
               "-o", "PreferredAuthentications=publickey",
               "-o", "PasswordAuthentication=no", "-o", "BatchMode=yes"]
    rc, out, err = run_ssh("demo", "id", extra=keyopts)
    check("demo publickey auth", rc == 0 and b"uid=1000(demo)" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    rc, out, err = run_ssh("root", "id", extra=keyopts)
    check("root publickey auth", rc == 0 and b"uid=0(root)" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    # A wrong key (different keypair) must be rejected.
    wrong_key = os.path.join(TMP, "wrong_ed25519")
    subprocess.run(["ssh-keygen", "-t", "ed25519", "-N", "", "-q", "-f", wrong_key], check=True)
    rc, out, err = run_ssh("demo", "id", extra=["-i", wrong_key, "-o", "IdentitiesOnly=yes",
                                                "-o", "PreferredAuthentications=publickey",
                                                "-o", "PasswordAuthentication=no",
                                                "-o", "BatchMode=yes"])
    check("unauthorized key rejected", rc != 0, "rc=%d" % rc)

    # ---- auth attempt limit ----
    print("== auth attempt limit (6 failures -> disconnect)")
    rc, out, err = run_ssh("demo", "id", askpass=askpass_wrong,
                           extra=["-o", "PreferredAuthentications=password",
                                  "-o", "PubkeyAuthentication=no",
                                  "-o", "NumberOfPasswordPrompts=6"], timeout=120)
    check("6 bad passwords rejected", rc != 0, "rc=%d" % rc)

    # ---- idle session survives >60 s ----
    print("== idle interactive session (70 s)")
    p = subprocess.Popen(ssh_common() + ["-tt", "-o", "PreferredAuthentications=password",
                                         "-o", "PubkeyAuthentication=no",
                                         "-o", "NumberOfPasswordPrompts=1",
                                         "demo@127.0.0.1"],
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, env=ssh_env(askpass_demo), bufsize=0)
    out_buf = []
    isel = selectors.DefaultSelector()
    isel.register(p.stdout, selectors.EVENT_READ)

    def ipump(seconds):
        end = time.time() + seconds
        while time.time() < end:
            for key, _ in isel.select(min(end - time.time(), 0.2)):
                try:
                    data = os.read(key.fileobj.fileno(), 4096)
                except OSError:
                    return
                if not data:
                    return
                out_buf.append(data)

    ipump(20)
    got_prompt = b"demo@knitos" in b"".join(out_buf)
    check("interactive shell ready", got_prompt, b"".join(out_buf)[-200:].decode("utf-8", "replace"))
    if got_prompt:
        t0 = time.time()
        time.sleep(70)
        try:
            p.stdin.write(b"id\n")
            p.stdin.flush()
        except OSError:
            pass
        deadline = time.time() + 20
        while time.time() < deadline and b"uid=1000(demo)" not in b"".join(out_buf):
            ipump(0.5)
        check("session alive after 70 s idle",
              b"uid=1000(demo)" in b"".join(out_buf),
              b"".join(out_buf)[-300:].decode("utf-8", "replace"))
        try:
            p.stdin.write(b"exit\n")
            p.stdin.flush()
        except OSError:
            pass
    try:
        p.terminate()
        p.wait(timeout=5)
    except Exception:
        p.kill()
    try:
        isel.unregister(p.stdout)
    except Exception:
        pass

    # ---- large output through the PTY ----
    print("== large output (cat /tmp/sh.elf, %d bytes expected after CRLF)" % sh_elf_out_len)
    rc, out, err = run_ssh("demo", "cat /tmp/sh.elf", extra=keyopts, timeout=180)
    check("cat /tmp/sh.elf exits 0", rc == 0, "rc=%d err=%r" % (rc, err[-300:]))
    check("large output intact (%d bytes)" % sh_elf_out_len,
          len(out) == sh_elf_out_len, "got %d bytes, expected %d" % (len(out), sh_elf_out_len))

    # ---- host key persistence across reboot ----
    print("== host key persistence")
    ks = subprocess.run(["ssh-keyscan", "-p", str(PORT), "-t", "ed25519", "127.0.0.1"],
                        stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                        stderr=subprocess.DEVNULL, timeout=30)
    hostkey1 = ks.stdout.decode("utf-8", "replace").strip()
    check("ssh-keyscan got host key", "ssh-ed25519" in hostkey1, hostkey1)
    stop_qemu()
    m = len(text())
    boot_and_login()
    ks = subprocess.run(["ssh-keyscan", "-p", str(PORT), "-t", "ed25519", "127.0.0.1"],
                        stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                        stderr=subprocess.DEVNULL, timeout=30)
    hostkey2 = ks.stdout.decode("utf-8", "replace").strip()
    check("host key is stable across reboot", hostkey1 == hostkey2 and bool(hostkey1),
          "%r != %r" % (hostkey1, hostkey2))

    if failures:
        print("[FAIL] ssh-smoke: %d check(s) failed: %s" % (len(failures), ", ".join(failures)))
        return 1
    print("[PASS] ssh-smoke: all checks passed")
    return 0


rc = 1
try:
    rc = main()
finally:
    stop_qemu()
    try:
        with open(os.path.join(logdir, "ssh-smoke-serial.log"), "w", encoding="utf-8") as f:
            f.write(text())
    except OSError:
        pass
    shutil.rmtree(TMP, ignore_errors=True)
sys.exit(rc)
PY

echo "[PASS] ssh-smoke overall"
