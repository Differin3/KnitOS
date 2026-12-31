#!/usr/bin/env bash
# ssh-smoke.sh — end-to-end SSHv2 test for KnitOS in headless QEMU.
#
# Boots myos.iso with user-mode networking, provisions authorized_keys over
# the serial console, then checks with the host OpenSSH client:
#   * password auth (demo/demo), wrong password, empty root password rejected,
#   * legacy FNV-1a shadow entry is accepted once and rehashed to PBKDF2,
#   * publickey auth (ssh-ed25519) for demo and root, foreign key rejected,
#   * 8 rapid sequential SSH exec sessions (handshake/fork churn without hangs),
#   * `sshkey add|list|remove` management and its root-only rule,
#   * SFTP subsystem: sftp put/get/ls/mkdir/rename/rm/rmdir and scp
#     upload/download of a 64 KiB file (OpenSSH SFTP mode),
#   * demo can publish /www/smoke.html and replace /www/index.html, and the
#     boot httpd (:8080) serves them (plus 404 for a missing file); nested
#     site assets (CSS, SVG, WOFF2) get correct Content-Type and bytes,
#   * user-shell tools: ls -l (perms/owner/size), ls -a (dotfiles), ls with
#     multiple paths, grep, rmdir, date, help/? (shell builtins + full kernel
#     help), and nano editing a file over an interactive PTY
#     (X, Ctrl+O, Ctrl+X, then sftp get),
#   * ftop renders two timer-driven frames without input and shows heap/ram
#     plus a correctly formatted 64.0M disk,
#   * the auth attempt limit,
#   * parallel sessions (two interactive + one exec at once),
#   * an interactive session survives > 60 s of idling,
#   * userland coreutils (mkdir/cp/mv/stat/chmod/chown/head/tail/wc/sort/
#     uniq/tee/base64/sha256sum) and shell redirection < > >> plus pipelines,
#   * tar/gzip/gunzip/zcat/zip/unzip (create, list, extract, relative paths,
#     pipelines) and host-side validation of the produced archives,
#   * find/ln/readlink (hard and symbolic links) and cut/tr/xxd/seq/
#     basename/dirname,
#   * a >20 KB binary output arrives without loss (PTY backpressure),
#   * parallel FS stress: 4 SFTP sessions upload 4x8 files concurrently and
#     all 32 are intact after a reboot (MOS FS locking/persistence),
#   * the host key is random and persisted across a reboot,
#   * /etc/ssh/sshd.conf: Port, PasswordAuthentication no, PermitRootLogin no,
#     MaxSessions 1 and Banner, applied via `systemctl restart sshd`.
#
# Requirements: qemu-system-i386, python3, OpenSSH client (ssh, sftp, scp,
# ssh-keygen).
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
import tarfile
import tempfile
import time
import urllib.error
import urllib.request
import gzip
import zipfile

root, img, logdir, qemu_bin = sys.argv[1:5]
HOST_SSH_PORT = int(os.environ.get("SSH_TEST_PORT", "2222"))
HOST_CFG_PORT = int(os.environ.get("SSH_TEST_CFG_PORT", "2223"))
HOST_HTTP_PORT = int(os.environ.get("SSH_TEST_HTTP_PORT", "18080"))
HOST_HTTPS_PORT = int(os.environ.get("SSH_TEST_HTTPS_PORT", "18443"))
PORT = HOST_SSH_PORT
TMP = tempfile.mkdtemp(prefix="knit-ssh-")


def make_key(name):
    path = os.path.join(TMP, name)
    subprocess.run(["ssh-keygen", "-t", "ed25519", "-N", "", "-q", "-f", path], check=True)
    with open(path + ".pub", "r", encoding="utf-8") as f:
        return path, f.read().split()[1]


key_path, pub_b64 = make_key("id_ed25519")
key2_path, pub2_b64 = make_key("id_ed25519_second")
wrong_key, _ = make_key("id_ed25519_wrong")
sh_elf_size = os.path.getsize(os.path.join(root, "user", "sh.elf"))
with open(os.path.join(root, "user", "sh.elf"), "rb") as f:
    sh_elf = f.read()
sh_elf_out_len = len(sh_elf) + sh_elf.count(b"\n")
sftp_local = os.path.join(TMP, "sftp-in.bin")
sftp_get = os.path.join(TMP, "sftp-out.bin")
scp_get = os.path.join(TMP, "scp-out.bin")
sftp_data = bytes(((i * 37 + 11) & 0xFF) for i in range(65536))
with open(sftp_local, "wb") as f:
    f.write(sftp_data)
tools_local = os.path.join(TMP, "tools-in.txt")
nano_local = os.path.join(TMP, "nano-in.txt")
nano_get = os.path.join(TMP, "nano-out.txt")
tools_data = b"alpha\nbeta\ngamma\n"
nano_data = b"hello\nworld\n"
with open(tools_local, "wb") as f:
    f.write(tools_data)
with open(nano_local, "wb") as f:
    f.write(nano_data)
www_local = os.path.join(TMP, "www-smoke.html")
www_index_local = os.path.join(TMP, "www-index.html")
www_data = b"<!doctype html><html><body><h1>demo-publish-ok</h1></body></html>\n"
www_index_data = b"<!doctype html><title>KnitOS index</title><p>index-by-demo</p>\n"
with open(www_local, "wb") as f:
    f.write(www_data)
with open(www_index_local, "wb") as f:
    f.write(www_index_data)
www_css_local = os.path.join(TMP, "www-app.css")
www_svg_local = os.path.join(TMP, "www-logo.svg")
www_woff_local = os.path.join(TMP, "www-font.woff2")
www_css_data = b"body{color:#123456;font-family:'IBM Plex Sans',sans-serif}\n"
www_svg_data = b'<svg xmlns="http://www.w3.org/2000/svg" width="8" height="8"></svg>\n'
www_woff_data = b"wOF2" + bytes(range(48))
with open(www_css_local, "wb") as f:
    f.write(www_css_data)
with open(www_svg_local, "wb") as f:
    f.write(www_svg_data)
with open(www_woff_local, "wb") as f:
    f.write(www_woff_data)
stress_local_dir = os.path.join(TMP, "fsstress")
os.makedirs(stress_local_dir, exist_ok=True)
stress_expected = {}
for w in range(4):
    for i in range(8):
        sname = "w%d_f%02d.bin" % (w, i)
        sprefix = ("W%02dF%02d-" % (w, i)).encode()
        sdata = sprefix + bytes(((w * 53 + i * 29 + k) & 0xFF) for k in range(512 - len(sprefix)))
        with open(os.path.join(stress_local_dir, sname), "wb") as f:
            f.write(sdata)
        stress_expected[sname] = sdata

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
    "-netdev", ("user,id=net0,hostfwd=tcp:127.0.0.1:%d-:22,"
                "hostfwd=tcp:127.0.0.1:%d-:2222,"
                "hostfwd=tcp:127.0.0.1:%d-:8080,"
                "hostfwd=tcp:127.0.0.1:%d-:8443") % (HOST_SSH_PORT, HOST_CFG_PORT,
                                                    HOST_HTTP_PORT, HOST_HTTPS_PORT),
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


def send_serial(line):
    proc.stdin.write(line.encode())
    proc.stdin.flush()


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
        "-o", "StrictHostKeyChecking=no",
        "-o", "UserKnownHostsFile=/dev/null",
        # TCG can need many seconds just to send the SSH banner; a short
        # timeout shows up as "Connection timed out during banner exchange".
        "-o", "ConnectTimeout=30",
        "-o", "LogLevel=ERROR",
    ]


def run_ssh(user, remote_cmd, askpass=None, extra=(), timeout=90, port=None):
    port = PORT if port is None else port
    args = (["ssh", "-p", str(port)] + list(extra) + ssh_common()
            + ["%s@127.0.0.1" % user, remote_cmd])
    # A session occasionally stalls under QEMU TCG (socket/session cleanup),
    # independently of the command. Retry only genuine client timeouts; auth
    # failures and expected non-zero statuses still return immediately.
    # Set SSH_TEST_RETRIES=1 to run without retries (stress mode).
    attempts = int(os.environ.get("SSH_TEST_RETRIES", "3"))
    for attempt in range(attempts):
        p = subprocess.Popen(args, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                             stderr=subprocess.PIPE, env=ssh_env(askpass))
        try:
            out, err = p.communicate(timeout=timeout)
        except subprocess.TimeoutExpired:
            p.kill()
            out, err = p.communicate()
            if attempt < attempts - 1:
                time.sleep(2.0)
                continue
            return 124, out, err
        if (p.returncode == 124 or
                (p.returncode == 255 and
                 b"timed out during banner exchange" in err)) and attempt < attempts - 1:
            time.sleep(2.0)
            continue
        return p.returncode, out, err
    return 124, b"", b""


def run_client(args, stdin_data=None, timeout=180):
    p = subprocess.Popen(args,
                         stdin=subprocess.PIPE if stdin_data is not None else subprocess.DEVNULL,
                         stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        out, err = p.communicate(input=stdin_data, timeout=timeout)
    except subprocess.TimeoutExpired:
        p.kill()
        out, err = p.communicate()
        return 124, out, err
    return p.returncode, out, err


class Interactive:
    def __init__(self, user, extra=(), askpass=None, port=None):
        port = PORT if port is None else port
        args = (["ssh", "-p", str(port), "-tt"] + list(extra) + ssh_common()
                + ["%s@127.0.0.1" % user])
        self.buf = []
        self.p = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, env=ssh_env(askpass), bufsize=0)
        self.sel = selectors.DefaultSelector()
        self.sel.register(self.p.stdout, selectors.EVENT_READ)

    def pump(self, seconds):
        end = time.time() + seconds
        while time.time() < end:
            for key, _ in self.sel.select(max(0, min(end - time.time(), 0.2))):
                try:
                    data = os.read(key.fileobj.fileno(), 4096)
                except OSError:
                    return
                if not data:
                    return
                self.buf.append(data)

    def text(self):
        return b"".join(self.buf)

    def wait_for(self, needle, timeout):
        t0 = time.time()
        while time.time() - t0 < timeout:
            self.pump(0.2)
            if needle in self.text():
                return True
        return False

    def send(self, data):
        try:
            self.p.stdin.write(data)
            self.p.stdin.flush()
            return True
        except OSError:
            return False

    def close(self):
        try:
            self.p.terminate()
            self.p.wait(timeout=5)
        except Exception:
            try:
                self.p.kill()
            except Exception:
                pass
        try:
            self.sel.unregister(self.p.stdout)
        except Exception:
            pass


failures = []


def check(label, ok, detail=""):
    print(("  [PASS] " if ok else "  [FAIL] ") + label + ((" — " + detail) if detail and not ok else ""))
    if not ok:
        failures.append(label)


def fnv1a(s):
    h = 2166136261
    for ch in s.encode():
        h ^= ch
        h = (h * 16777619) & 0xFFFFFFFF
    return "%08x" % h


PASSWORD_OPTS = ["-o", "PreferredAuthentications=password",
                 "-o", "PubkeyAuthentication=no", "-o", "NumberOfPasswordPrompts=1"]
KEY_OPTS = ["-i", key_path, "-o", "IdentitiesOnly=yes",
            "-o", "PreferredAuthentications=publickey",
            "-o", "PasswordAuthentication=no", "-o", "BatchMode=yes"]


def main():
    global proc
    print("== boot + serial root login")
    boot_and_login()
    print("  [PASS] boot + serial login")

    out = serial_cmd("ls -l /etc", "ssh_host_ed25519_key", label="host key file listed")
    check("host key is 32 bytes, mode 0600",
          "ssh_host_ed25519_key" in out and "mode=384" in out and "size=32" in out,
          out[-300:])

    # The shipped /www/index.html is a KnitOS landing page; demo replaces it
    # later in this suite, so check it before publishing.
    default_page = b""
    for _ in range(20):
        try:
            with urllib.request.urlopen(
                    "http://127.0.0.1:%d/" % HOST_HTTP_PORT, timeout=5) as r:
                default_page = r.read()
            if default_page:
                break
        except Exception:
            time.sleep(0.5)
    check("default /www/index.html is the KnitOS site",
          b"KnitOS" in default_page and b"TLS 1.3" in default_page and
          b"Lua 5.4" in default_page,
          "bytes=%d" % len(default_page))

    print("== provision authorized_keys + legacy FNV shadow, reboot")
    serial_cmd("mkdir /root/.ssh", "Directory created", label="mkdir /root/.ssh")
    serial_cmd("mkdir /home/demo/.ssh", "Directory created", label="mkdir /home/demo/.ssh")
    serial_cmd("write /root/.ssh/authorized_keys ssh-ed25519 " + pub_b64, "File created", label="write root key")
    serial_cmd("write /home/demo/.ssh/authorized_keys ssh-ed25519 " + pub_b64, "File created", label="write demo key")
    legacy = "demo|deadbeef|" + fnv1a("deadbeefdemo")
    serial_cmd("write /etc/shadow " + legacy, "File created", label="write legacy FNV shadow")
    stop_qemu()
    boot_and_login()
    print("  [PASS] rebooted with legacy shadow")

    # ---- password auth + FNV -> PBKDF2 migration ----
    print("== password auth + legacy hash migration")
    rc, out, err = run_ssh("demo", "id", askpass=askpass_demo,
                           extra=PASSWORD_OPTS + ["-o", "LogLevel=ERROR"])
    check("legacy FNV password login accepted + migrated", rc == 0 and b"uid=1000(demo)" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    shadow = serial_cmd("cat /etc/shadow", "demo|", label="read shadow after migration")
    check("shadow rehashed to PBKDF2", "deadbeef" not in shadow and "|60000|" in shadow,
          shadow[-300:])
    rc, out, err = run_ssh("demo", "id", askpass=askpass_demo, extra=PASSWORD_OPTS)
    check("demo/demo password auth (PBKDF2)", rc == 0 and b"uid=1000(demo)" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "id", askpass=askpass_wrong, extra=PASSWORD_OPTS)
    check("wrong password rejected", rc != 0 and b"uid=" not in out, "rc=%d" % rc)
    rc, out, err = run_ssh("root", "id", askpass=askpass_empty, extra=PASSWORD_OPTS)
    check("empty root password rejected over SSH", rc != 0, "rc=%d" % rc)

    # ---- publickey auth ----
    print("== publickey auth")
    rc, out, err = run_ssh("demo", "id", extra=KEY_OPTS)
    check("demo publickey auth", rc == 0 and b"uid=1000(demo)" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("root", "id", extra=KEY_OPTS)
    check("root publickey auth", rc == 0 and b"uid=0(root)" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "id", extra=[
        "-i", wrong_key, "-o", "IdentitiesOnly=yes",
        "-o", "PreferredAuthentications=publickey",
        "-o", "PasswordAuthentication=no", "-o", "BatchMode=yes"])
    check("unauthorized key rejected", rc != 0, "rc=%d" % rc)

    # ---- rapid reconnect stress (no stuck banners/forks) ----
    print("== rapid SSH reconnect stress (8 sequential sessions)")
    rapid_fail = []
    for i in range(8):
        rc, out, err = run_ssh("demo", "id", extra=KEY_OPTS, timeout=30)
        if rc != 0 or b"uid=1000(demo)" not in out:
            rapid_fail.append((i, rc, out[-80:], err[-80:]))
    check("8 rapid SSH sessions succeed", not rapid_fail, repr(rapid_fail))

    # ---- sshkey builtin ----
    print("== sshkey add/list/remove")
    rc, out, err = run_ssh("root", "sshkey add demo " + pub2_b64, extra=KEY_OPTS)
    check("root adds demo key via sshkey", rc == 0 and b"added key for demo" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    key2_opts = ["-i", key2_path, "-o", "IdentitiesOnly=yes",
                 "-o", "PreferredAuthentications=publickey",
                 "-o", "PasswordAuthentication=no", "-o", "BatchMode=yes"]
    rc, out, err = run_ssh("demo", "id", extra=key2_opts)
    check("second key logs in as demo", rc == 0 and b"uid=1000(demo)" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("root", "sshkey list demo", extra=KEY_OPTS)
    check("sshkey list shows key", rc == 0 and pub2_b64.encode() in out,
          "rc=%d out=%r" % (rc, out[-300:]))
    rc, out, err = run_ssh("demo", "sshkey add root " + pub2_b64, extra=KEY_OPTS)
    check("sshkey denied for non-root", b"permission denied" in out, "out=%r" % out[-200:])
    rc, out, err = run_ssh("root", "sshkey remove demo " + pub2_b64, extra=KEY_OPTS)
    check("root removes demo key via sshkey", rc == 0 and b"removed" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "id", extra=key2_opts)
    check("removed key no longer logs in", rc != 0, "rc=%d" % rc)

    # ---- sftp / scp (SFTP subsystem) ----
    print("== sftp / scp (64 KiB transfer + remote file operations)")
    tool_opts = ["-P", str(PORT), "-i", key_path, "-o", "IdentitiesOnly=yes",
                 "-o", "StrictHostKeyChecking=no", "-o", "UserKnownHostsFile=/dev/null",
                 "-o", "BatchMode=yes", "-o", "LogLevel=ERROR"]
    batch = (
        "put %s /home/demo/sftp_put.bin\n"
        "ls -l /home/demo\n"
        "get /home/demo/sftp_put.bin %s\n"
        "mkdir /home/demo/sftp_dir\n"
        "rename /home/demo/sftp_put.bin /home/demo/sftp_renamed.bin\n"
        "ls /home/demo\n"
        "rm /home/demo/sftp_renamed.bin\n"
        "rmdir /home/demo/sftp_dir\n"
        "put %s /home/demo/tools_test.txt\n"
        "put %s /home/demo/nano_test.txt\n"
    ) % (sftp_local, sftp_get, tools_local, nano_local)
    rc, out, err = run_client(["sftp", "-b", "-"] + tool_opts + ["demo@127.0.0.1"],
                              batch.encode(), timeout=240)
    got_ok = os.path.exists(sftp_get) and open(sftp_get, "rb").read() == sftp_data
    check("sftp put/ls/get/mkdir/rename/rm/rmdir", rc == 0 and got_ok and b"sftp_put.bin" in out,
          "rc=%d got_ok=%s out=%r err=%r" % (rc, got_ok, out[-300:], err[-300:]))
    rc, out, err = run_client(["scp"] + tool_opts + [sftp_local, "demo@127.0.0.1:/home/demo/scp_put.bin"],
                              timeout=240)
    check("scp upload (SFTP mode)", rc == 0, "rc=%d out=%r err=%r" % (rc, out[-200:], err[-300:]))
    rc, out, err = run_client(["scp"] + tool_opts + ["demo@127.0.0.1:/home/demo/scp_put.bin", scp_get],
                              timeout=240)
    got_ok = os.path.exists(scp_get) and open(scp_get, "rb").read() == sftp_data
    check("scp download (SFTP mode)", rc == 0 and got_ok,
          "rc=%d got_ok=%s err=%r" % (rc, got_ok, err[-300:]))
    rc, out, err = run_ssh("demo", "rm /home/demo/scp_put.bin", extra=KEY_OPTS)
    check("cleanup scp file", rc == 0, "rc=%d err=%r" % (rc, err[-200:]))
    time.sleep(1.0)

    # ---- /www publishing + boot httpd static serving ----
    print("== /www publishing (demo) + httpd serving")
    www_script = ("mkdir /www/assets\n"
                  "put %s /www/smoke.html\n"
                  "put %s /www/index.html\n"
                  "put %s /www/assets/app.css\n"
                  "put %s /www/assets/logo.svg\n"
                  "put %s /www/assets/font.woff2\n") % (
        www_local, www_index_local, www_css_local, www_svg_local, www_woff_local)
    rc, out, err = run_client(["sftp", "-b", "-"] + tool_opts + ["demo@127.0.0.1"],
                              www_script.encode(), timeout=90)
    check("demo writes /www/smoke.html and replaces index.html", rc == 0,
          "rc=%d err=%r" % (rc, err[-300:]))

    def fetch(path, tries=12):
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        last = None
        for _ in range(tries):
            try:
                with opener.open("http://127.0.0.1:%d%s" % (HOST_HTTP_PORT, path),
                                 timeout=10) as r:
                    return r.status, r.read(), r.headers.get("Content-Type", "")
            except urllib.error.HTTPError as e:
                try:
                    body = e.read()
                except Exception:
                    body = b""
                return e.code, body, e.headers.get("Content-Type", "") if e.headers else ""
            except Exception as e:
                last = e
                time.sleep(0.5)
        return 0, b"", repr(last)

    status, body, ctype = fetch("/smoke.html")
    check("httpd serves /www/smoke.html", status == 200 and body == www_data and "text/html" in ctype,
          "status=%r body=%r ctype=%r" % (status, body[:120], ctype))
    status, body, ctype = fetch("/")
    check("httpd serves /www/index.html at /", status == 200 and body == www_index_data,
          "status=%r body=%r" % (status, body[:120]))
    status, body, ctype = fetch("/definitely-missing.html")
    check("httpd returns 404 for missing file", status == 404, "status=%r" % status)
    status, body, ctype = fetch("/assets/app.css")
    check("httpd serves CSS asset", status == 200 and body == www_css_data and
          "text/css" in ctype, "status=%r ctype=%r" % (status, ctype))
    status, body, ctype = fetch("/assets/logo.svg")
    check("httpd serves SVG asset", status == 200 and body == www_svg_data and
          "image/svg+xml" in ctype, "status=%r ctype=%r" % (status, ctype))
    status, body, ctype = fetch("/assets/font.woff2")
    check("httpd serves WOFF2 font", status == 200 and body == www_woff_data and
          "font/woff2" in ctype, "status=%r ctype=%r" % (status, ctype))
    time.sleep(0.5)

    # ---- Lua 5.4 + CGI ----
    print("== Lua 5.4 + CGI")
    rc, out, err = run_ssh(
        "demo",
        "lua -v; lua -e 'print(\"LUA\", 1+2, 2^10, string.upper(\"hi\"))'",
        extra=KEY_OPTS, timeout=60)
    check("Lua 5.4 CLI runs core libraries",
          rc == 0 and b"Lua 5.4.8" in out and b"LUA\t3\t1024.0\tHI" in out,
          "rc=%d out=%r err=%r" % (rc, out[-300:], err[-200:]))
    cgi_src = ("print(\"Content-Type: text/plain\\r\\n\\r\\nhello \".."
               "os.getenv(\"QUERY_STRING\"))")
    rc, out, err = run_ssh(
        "demo",
        "mkdir -p /www/cgi-bin; echo '" + cgi_src +
        "' > /www/cgi-bin/lua_test.lua",
        extra=KEY_OPTS, timeout=60)
    status, body, ctype = fetch("/cgi-bin/lua_test.lua?x=1")
    check("Lua CGI runs under httpd with QUERY_STRING",
          status == 200 and body.strip() == b"hello x=1" and "text/plain" in ctype,
          "status=%s ctype=%r body=%r rc=%d err=%r" %
          (status, ctype, body[-200:], rc, err[-200:]))

    # ---- HTTPS (TLS 1.3) ----
    print("== HTTPS (TLS 1.3)")
    import ssl
    import http.client
    tls_ctx = ssl._create_unverified_context()
    def fetch_https(path, tries=12):
        last = None
        for _ in range(tries):
            try:
                conn = http.client.HTTPSConnection(
                    "127.0.0.1", HOST_HTTPS_PORT, context=tls_ctx, timeout=10)
                conn.connect()
                version = conn.sock.version() if conn.sock else ""
                conn.request("GET", path)
                r = conn.getresponse()
                body = r.read()
                ctype = r.getheader("Content-Type", "")
                conn.close()
                return r.status, body, ctype, version
            except Exception as e:
                last = e
                time.sleep(0.5)
        return 0, b"", repr(last), ""
    status, body, ctype, tlsver = fetch_https("/")
    check("HTTPS serves index over TLS 1.3",
          status == 200 and body == www_index_data and tlsver == "TLSv1.3",
          "status=%r tls=%r body=%r" % (status, tlsver, body[:120]))
    status, body, ctype, tlsver = fetch_https("/cgi-bin/lua_test.lua?x=1")
    check("HTTPS runs Lua CGI",
          status == 200 and body.strip() == b"hello x=1" and "text/plain" in ctype,
          "status=%s ctype=%r body=%r tls=%r" %
          (status, ctype, body[-200:], tlsver))

    # ---- user shell tools: ls -l, grep, rmdir, date, nano ----
    print("== user shell tools (ls -l, grep, rmdir, date, nano)")
    rc, out, err = run_ssh("demo", "ls -l /home/demo", extra=KEY_OPTS)
    check("ls -l shows perms/owner/size", rc == 0 and b"-rw" in out and
          b"1000:1000" in out and b"tools_test.txt" in out,
          "rc=%d out=%r" % (rc, out[-300:]))
    rc, out, err = run_ssh("root", "ls -l /home/demo", extra=KEY_OPTS)
    check("root ls -l works", rc == 0 and b"-rw" in out and
          b"1000:1000" in out and b"tools_test.txt" in out,
          "rc=%d out=%r" % (rc, out[-300:]))
    # The default help language is Russian; pin English for the base tests.
    run_ssh("root", "lang en", extra=KEY_OPTS)
    rc, out, err = run_ssh("demo", "help", extra=KEY_OPTS)
    check("help lists shell + kernel commands", rc == 0 and b"builtins:" in out and
          b"nano <file>" in out and b"=== Commands (help / ?) ===" in out,
          "rc=%d out=%r" % (rc, out[-300:]))
    rc, out, err = run_ssh("demo", "?", extra=KEY_OPTS)
    check("? is a help alias", rc == 0 and b"builtins:" in out and
          b"=== Commands (help / ?) ===" in out,
          "rc=%d out=%r" % (rc, out[-300:]))
    rc, out, err = run_ssh("root", "help", extra=KEY_OPTS)
    check("root help works", rc == 0 and b"builtins:" in out and
          b"=== Commands (help / ?) ===" in out,
          "rc=%d out=%r" % (rc, out[-300:]))
    rc, out, err = run_ssh("root", "lang ru", extra=KEY_OPTS)
    check("lang ru writes /etc/locale",
          rc == 0 and b"locale: ru" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("root", "help", extra=KEY_OPTS)
    check("help switches to Russian",
          rc == 0 and "=== Команды (help / ?) ===".encode("utf-8") in out and
          "Оболочка пользователя KnitOS".encode("utf-8") in out and
          "Файлы:".encode("utf-8") in out,
          "rc=%d out=%r" % (rc, out[-400:]))
    rc, out, err = run_ssh("root", "lang en", extra=KEY_OPTS)
    check("lang en restores English",
          rc == 0 and b"locale: en" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "help", extra=KEY_OPTS)
    check("help is English after lang en",
          rc == 0 and b"=== Commands (help / ?) ===" in out and b"Files:" in out,
          "rc=%d out=%r" % (rc, out[-300:]))
    rc, out, err = run_ssh("demo", "touch /home/demo/.ls_hidden", extra=KEY_OPTS)
    rc, out, err = run_ssh("demo", "ls", extra=KEY_OPTS)
    check("ls hides dotfiles", rc == 0 and b".ls_hidden" not in out,
          "rc=%d out=%r" % (rc, out[-200:]))
    rc, out, err = run_ssh("demo", "ls -a", extra=KEY_OPTS)
    check("ls -a shows dotfiles", rc == 0 and b".ls_hidden" in out,
          "rc=%d out=%r" % (rc, out[-200:]))
    rc, out, err = run_ssh("demo", "ls /home/demo /www", extra=KEY_OPTS)
    check("ls multiple paths", rc == 0 and b"/home/demo:" in out and b"/www:" in out and
          b"tools_test.txt" in out and b"index.html" in out,
          "rc=%d out=%r" % (rc, out[-300:]))
    run_ssh("demo", "rm /home/demo/.ls_hidden", extra=KEY_OPTS)
    rc, out, err = run_ssh("demo", "grep beta /home/demo/tools_test.txt", extra=KEY_OPTS)
    check("grep finds line", rc == 0 and out.strip().endswith(b"beta") and b"alpha" not in out,
          "rc=%d out=%r" % (rc, out[-200:]))
    rc, out, err = run_ssh("demo", "grep -n -i ALPHA /home/demo/tools_test.txt", extra=KEY_OPTS)
    check("grep -n -i", rc == 0 and b"1:alpha" in out, "rc=%d out=%r" % (rc, out[-200:]))
    rc, out, err = run_ssh("demo", "grep -v beta /home/demo/tools_test.txt", extra=KEY_OPTS)
    check("grep -v", rc == 0 and b"alpha" in out and b"gamma" in out and b"beta" not in out,
          "rc=%d out=%r" % (rc, out[-200:]))
    rc, out, err = run_ssh("demo", "date", extra=KEY_OPTS)
    check("date has no usage noise", rc == 0 and b"Usage: setdate" not in out,
          "rc=%d out=%r" % (rc, out[-200:]))
    rc, out, err = run_ssh("demo", "mkdir /home/demo/rmtest", extra=KEY_OPTS)
    rc2, out2, err2 = run_ssh("demo", "rmdir /home/demo/rmtest", extra=KEY_OPTS)
    check("rmdir removes empty dir", rc == 0 and rc2 == 0 and
          b"not found" not in out2 and b"failed" not in out2,
          "rc=%d rc2=%d out2=%r err2=%r" % (rc, rc2, out2[-200:], err2[-200:]))
    nano_ready = nano_started = nano_exited = False
    data_ok = False
    rc = 124
    err = b""
    nano_text = b""
    for attempt in range(2):
        if attempt and os.path.exists(nano_get):
            os.unlink(nano_get)
        s = Interactive("demo", extra=KEY_OPTS)
        try:
            nano_ready = s.wait_for(b"demo@knitos", 25)
            if not nano_ready:
                nano_text = s.text()[-300:]
                continue
            s.send(b"nano /home/demo/nano_test.txt\n")
            nano_started = s.wait_for(b"KnitOS nano", 20)
            if not nano_started:
                nano_text = s.text()[-300:]
                continue
            s.send(b"X")
            s.pump(0.8)
            s.send(b"\x0f")   # Ctrl+O = save
            s.pump(0.8)
            s.send(b"\x18")   # Ctrl+X = exit
            nano_exited = s.wait_for(b"demo@knitos", 25)
            nano_text = s.text()[-300:]
            if not nano_exited:
                continue
        finally:
            s.close()
        rc, out, err = run_client(["sftp", "-b", "-"] + tool_opts + ["demo@127.0.0.1"],
                                  ("get /home/demo/nano_test.txt %s\n" % nano_get).encode(),
                                  timeout=90)
        data_ok = os.path.exists(nano_get) and open(nano_get, "rb").read() == b"Xhello\nworld\n"
        if data_ok:
            break
        time.sleep(1.0)
    check("nano: interactive shell ready", nano_ready, "text=%r" % nano_text)
    check("nano starts in PTY", nano_started, "text=%r" % nano_text)
    check("nano saves and exits", nano_exited, "text=%r" % nano_text)
    check("nano edit persisted", rc == 0 and data_ok,
          "rc=%d data_ok=%s err=%r" % (rc, data_ok, err[-200:]))
    time.sleep(1.0)

    # ---- ftop resource monitor ----
    print("== ftop resource monitor")
    rc, out, err = run_ssh("demo", "ftop 2", extra=KEY_OPTS, timeout=25)
    check("ftop 2 renders two live frames and exits",
          rc == 0 and out.count(b"ftop - KnitOS resource monitor") >= 2,
          "rc=%d frames=%d err=%r" % (rc, out.count(b"ftop - KnitOS resource monitor"), err[-200:]))
    check("ftop shows heap/ram and formats 64 MiB as 64.0M",
          b"heap  " in out and b"ram total " in out and b"64.0M" in out,
          "out=%r" % out[-300:])

    # ---- auth attempt limit ----
    print("== auth attempt limit (6 failures -> disconnect)")
    rc, out, err = run_ssh("demo", "id", askpass=askpass_wrong,
                           extra=["-o", "PreferredAuthentications=password",
                                  "-o", "PubkeyAuthentication=no",
                                  "-o", "NumberOfPasswordPrompts=6"], timeout=150)
    check("6 bad passwords rejected", rc != 0, "rc=%d" % rc)
    time.sleep(1.5)

    # ---- parallel sessions ----
    print("== parallel sessions (2 interactive + 1 exec)")
    s1 = Interactive("demo", extra=KEY_OPTS)
    s2 = Interactive("demo", extra=KEY_OPTS)
    ok1 = s1.wait_for(b"demo@knitos", 20)
    ok2 = s2.wait_for(b"demo@knitos", 20)
    check("two interactive sessions ready", ok1 and ok2,
          "s1=%r s2=%r" % (s1.text()[-200:], s2.text()[-200:]))
    if ok1 and ok2:
        rc, out, err = run_ssh("demo", "id", extra=KEY_OPTS, timeout=30)
        check("third session executes while two are open",
              rc == 0 and b"uid=1000(demo)" in out,
              "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
        s1.send(b"id\n")
        s2.send(b"id\n")
        alive1 = s1.wait_for(b"uid=1000(demo)", 15)
        alive2 = s2.wait_for(b"uid=1000(demo)", 15)
        check("both open sessions still respond", alive1 and alive2)
    s1.close()
    s2.close()
    time.sleep(1)

    # ---- idle session survives >60 s ----
    print("== idle interactive session (70 s)")
    s = Interactive("demo", extra=KEY_OPTS)
    ready = s.wait_for(b"demo@knitos", 25)
    check("interactive shell ready", ready, s.text()[-200:].decode("utf-8", "replace"))
    if ready:
        time.sleep(70)
        still_open = s.p.poll() is None
        s.send(b"id\n")
        alive = s.wait_for(b"uid=1000(demo)", 20)
        check("session alive after 70 s idle", still_open and alive,
              "poll=%r out=%r" % (s.p.poll(), s.text()[-300:]))
    s.close()
    time.sleep(1)

    # ---- large output through the PTY ----
    print("== large output (cat /tmp/sh.elf, %d bytes expected after CRLF)" % sh_elf_out_len)
    rc, out, err = run_ssh("demo", "cat /tmp/sh.elf", extra=KEY_OPTS, timeout=180)
    check("cat /tmp/sh.elf exits 0", rc == 0, "rc=%d err=%r" % (rc, err[-300:]))
    check("large output intact (%d bytes)" % sh_elf_out_len,
          len(out) == sh_elf_out_len, "got %d bytes, expected %d" % (len(out), sh_elf_out_len))

    # ---- userland coreutils + shell redirection ----
    print("== userland coreutils + shell redirection")
    cu = "/home/demo/cu"

    def text_lines(data):
        return data.replace(b"\r\n", b"\n").strip().splitlines()

    rc, out, err = run_ssh("demo", "mkdir -p %s/sub" % cu, extra=KEY_OPTS)
    check("mkdir -p creates directories via userland utility",
          rc == 0 and b"failed" not in out and b"Directory created" not in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    rc, out, err = run_ssh("demo", "echo alpha > %s/a.txt" % cu, extra=KEY_OPTS)
    check("shell redirection > creates a file", rc == 0 and b"not found" not in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "echo beta >> %s/a.txt" % cu, extra=KEY_OPTS)
    check("shell redirection >> appends to a file", rc == 0 and b"not found" not in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "cat %s/a.txt" % cu, extra=KEY_OPTS)
    check("redirection content is alpha/beta",
          rc == 0 and text_lines(out) == [b"alpha", b"beta"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    rc, out, err = run_ssh("demo", "head -n 1 < %s/a.txt" % cu, extra=KEY_OPTS)
    check("input redirection + head", rc == 0 and text_lines(out) == [b"alpha"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    rc, out, err = run_ssh("demo", "cp %s/a.txt %s/sub" % (cu, cu), extra=KEY_OPTS)
    check("cp copies a file into a directory",
          rc == 0 and b"failed" not in out and b"Copied" not in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "mv %s/sub/a.txt %s/sub/c.txt" % (cu, cu), extra=KEY_OPTS)
    check("mv renames a file",
          rc == 0 and b"failed" not in out and b"Moved" not in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "chmod 600 %s/sub/c.txt" % cu, extra=KEY_OPTS)
    check("chmod sets mode 600",
          rc == 0 and b"failed" not in out and b"OK" not in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "stat %s/sub/c.txt" % cu, extra=KEY_OPTS)
    check("stat shows size=11 and mode=600",
          rc == 0 and b"size=11" in out and b"mode=600" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    rc, out, err = run_ssh("demo", "head -n 1 %s/sub/c.txt" % cu, extra=KEY_OPTS)
    check("head -n 1", rc == 0 and text_lines(out) == [b"alpha"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "tail -n 1 %s/sub/c.txt" % cu, extra=KEY_OPTS)
    check("tail -n 1", rc == 0 and text_lines(out) == [b"beta"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "wc -l %s/sub/c.txt" % cu, extra=KEY_OPTS)
    check("wc -l", rc == 0 and out.strip().startswith(b"2 "),
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "sort -r %s/sub/c.txt" % cu, extra=KEY_OPTS)
    check("sort -r", rc == 0 and text_lines(out) == [b"beta", b"alpha"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    rc, out, err = run_ssh("demo", "cp %s/a.txt %s/d.txt" % (cu, cu), extra=KEY_OPTS)
    rc, out, err = run_ssh("demo", "cat %s/a.txt >> %s/d.txt" % (cu, cu), extra=KEY_OPTS)
    rc, out, err = run_ssh("demo", "sort %s/d.txt | uniq" % cu, extra=KEY_OPTS)
    check("uniq collapses adjacent duplicates in a pipeline",
          rc == 0 and text_lines(out) == [b"alpha", b"beta"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    rc, out, err = run_ssh("demo", "base64 %s/sub/c.txt" % cu, extra=KEY_OPTS)
    check("base64 encodes alpha/beta",
          rc == 0 and text_lines(out) == [b"YWxwaGEKYmV0YQo="],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "sha256sum %s/sub/c.txt" % cu, extra=KEY_OPTS)
    expected_sha = b"e49c81e2d2f84e259d40e2fb8192f3bcd198b355184845d76d8f58807d0d78ee"
    check("sha256sum matches host SHA-256 of alpha/beta",
          rc == 0 and out.strip().startswith(expected_sha),
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    rc, out, err = run_ssh("root", "touch %s/rootfile.txt" % cu, extra=KEY_OPTS)
    rc, out, err = run_ssh("root", "chown 1000:1000 %s/rootfile.txt" % cu, extra=KEY_OPTS)
    rc, out, err = run_ssh("demo", "stat %s/rootfile.txt" % cu, extra=KEY_OPTS)
    check("chown sets uid and gid (root changes root-owned file to demo)",
          rc == 0 and b"uid=1000" in out and b"gid=1000" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    rc, out, err = run_ssh("demo", "echo gamma | tee %s/t.txt" % cu, extra=KEY_OPTS)
    check("tee in a pipeline writes stdout", rc == 0 and b"gamma" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "cat %s/t.txt" % cu, extra=KEY_OPTS)
    check("tee wrote the file", rc == 0 and text_lines(out) == [b"gamma"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    rc, out, err = run_ssh("demo", "cat %s/a.txt | sort -r > %s/sorted.txt" % (cu, cu),
                           extra=KEY_OPTS)
    rc, out, err = run_ssh("demo", "cat %s/sorted.txt" % cu, extra=KEY_OPTS)
    check("pipeline with output redirection",
          rc == 0 and text_lines(out) == [b"beta", b"alpha"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    # ---- archive utilities: tar, gzip/gunzip/zcat, zip/unzip ----
    print("== archive utilities (tar/gzip/gunzip/zcat/zip/unzip)")
    ar = "/home/demo/ar"

    rc, out, err = run_ssh("demo", "mkdir -p ar/src/sub", extra=KEY_OPTS)
    check("relative mkdir -p works", rc == 0 and b"failed" not in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "echo hello > ar/src/a.txt", extra=KEY_OPTS)
    rc, out, err = run_ssh("demo", "echo world > ar/src/sub/b.txt", extra=KEY_OPTS)
    rc, out, err = run_ssh("demo", "stat ar/src/a.txt", extra=KEY_OPTS)
    check("relative path stat works", rc == 0 and b"size=6" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    rc, out, err = run_ssh("demo", "tar cf %s/src.tar -C %s/src ." % (ar, ar), extra=KEY_OPTS)
    check("tar creates an archive with -C",
          rc == 0 and b"tar: " not in out and b"tar: " not in err,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "tar tf ar/src.tar", extra=KEY_OPTS)
    members = set(text_lines(out))
    check("tar lists members",
          rc == 0 and {b".", b"./a.txt", b"./sub", b"./sub/b.txt"} <= members,
          "rc=%d out=%r err=%r" % (rc, out[-300:], err[-200:]))
    rc, out, err = run_ssh("demo", "mkdir -p ar/out", extra=KEY_OPTS)
    rc, out, err = run_ssh("demo", "tar xf ar/src.tar -C ar/out", extra=KEY_OPTS)
    check("tar extracts relative archive into -C destination",
          rc == 0 and b"tar: " not in out and b"tar: " not in err,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "cat ar/out/a.txt", extra=KEY_OPTS)
    check("tar extracted a.txt", rc == 0 and text_lines(out) == [b"hello"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "cat ar/out/sub/b.txt", extra=KEY_OPTS)
    check("tar extracted nested sub/b.txt", rc == 0 and text_lines(out) == [b"world"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    rc, out, err = run_ssh("demo", "gzip -c ar/src/a.txt > ar/a.txt.gz", extra=KEY_OPTS)
    check("gzip -c writes a gzip filter", rc == 0,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "gunzip -c ar/a.txt.gz", extra=KEY_OPTS)
    check("gunzip -c round-trips the file", rc == 0 and text_lines(out) == [b"hello"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "zcat ar/a.txt.gz", extra=KEY_OPTS)
    check("zcat decompresses to stdout", rc == 0 and text_lines(out) == [b"hello"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "gzip ar/src/a.txt", extra=KEY_OPTS)
    rc, out, err = run_ssh("demo", "ls ar/src", extra=KEY_OPTS)
    ls_lines = text_lines(out)
    check("gzip file mode replaces a.txt with a.txt.gz",
          rc == 0 and b"a.txt.gz" in ls_lines and b"a.txt" not in ls_lines,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "gunzip ar/src/a.txt.gz", extra=KEY_OPTS)
    rc, out, err = run_ssh("demo", "cat ar/src/a.txt", extra=KEY_OPTS)
    check("gunzip file mode restores a.txt", rc == 0 and text_lines(out) == [b"hello"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    rc, out, err = run_ssh("demo", "tar cf - -C /home/demo/ar/src . | gzip > ar/src.tar.gz",
                           extra=KEY_OPTS)
    rc, out, err = run_ssh("demo", "gunzip < ar/src.tar.gz | tar tf -", extra=KEY_OPTS)
    members = set(text_lines(out))
    check("tar|gzip and gunzip|tar pipelines",
          rc == 0 and {b"./a.txt", b"./sub/b.txt"} <= members and b"tar: " not in err,
          "rc=%d out=%r err=%r" % (rc, out[-300:], err[-200:]))

    rc, out, err = run_ssh("demo", "zip /home/demo/ar/src.zip ar/src", extra=KEY_OPTS)
    check("zip creates an archive from a relative path",
          rc == 0 and b"zip: " not in out and b"zip: " not in err,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "unzip -l ar/src.zip", extra=KEY_OPTS)
    check("unzip -l lists files and directory entries",
          rc == 0 and b"ar/src/a.txt" in out and b"ar/src/sub/b.txt" in out
          and b"ar/src/sub/" in out,
          "rc=%d out=%r err=%r" % (rc, out[-300:], err[-200:]))
    rc, out, err = run_ssh("demo", "unzip ar/src.zip -d ar/zout", extra=KEY_OPTS)
    check("unzip extracts into -d destination",
          rc == 0 and b"unzip: " not in out and b"unzip: " not in err,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "cat ar/zout/ar/src/a.txt", extra=KEY_OPTS)
    check("unzip extracted a.txt", rc == 0 and text_lines(out) == [b"hello"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "cat ar/zout/ar/src/sub/b.txt", extra=KEY_OPTS)
    check("unzip extracted nested sub/b.txt", rc == 0 and text_lines(out) == [b"world"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    host_arch = tempfile.mkdtemp(prefix="knit-arch-")
    batch = (
        "get /home/demo/ar/src.tar %s/src.tar\n"
        "get /home/demo/ar/a.txt.gz %s/a.txt.gz\n"
        "get /home/demo/ar/src.tar.gz %s/src.tar.gz\n"
        "get /home/demo/ar/src.zip %s/src.zip\n"
    ) % (host_arch, host_arch, host_arch, host_arch)
    rc, out, err = run_client(["sftp", "-b", "-"] + tool_opts + ["demo@127.0.0.1"],
                              batch.encode(), timeout=60)
    try:
        host_ok = rc == 0
        with tarfile.open(os.path.join(host_arch, "src.tar")) as t:
            host_ok = host_ok and "./a.txt" in t.getnames()
        with gzip.open(os.path.join(host_arch, "a.txt.gz"), "rb") as g:
            host_ok = host_ok and g.read() == b"hello\n"
        with tarfile.open(os.path.join(host_arch, "src.tar.gz"), "r:gz") as t:
            host_ok = host_ok and "./sub/b.txt" in t.getnames()
        with zipfile.ZipFile(os.path.join(host_arch, "src.zip")) as z:
            host_ok = host_ok and z.testzip() is None and z.read("ar/src/sub/b.txt") == b"world\n"
        check("host tar/gzip/zipfile read the KnitOS archives", host_ok,
              "rc=%d err=%r" % (rc, err[-300:]))
    except Exception as e:
        check("host tar/gzip/zipfile read the KnitOS archives", False, repr(e))
    finally:
        shutil.rmtree(host_arch, ignore_errors=True)

    # ---- search, links, text and tiny utilities ----
    print("== find/ln/readlink and text utilities")
    tb = "/home/demo/tools"
    run_ssh("demo", "mkdir -p tools/sub", extra=KEY_OPTS)
    run_ssh("demo", "echo alpha > tools/a.txt", extra=KEY_OPTS)
    run_ssh("demo", "echo beta > tools/sub/b.txt", extra=KEY_OPTS)
    run_ssh("demo", "echo skip > tools/c.log", extra=KEY_OPTS)

    rc, out, err = run_ssh("demo", "find tools -name '*.txt' -type f", extra=KEY_OPTS)
    found = set(text_lines(out))
    check("find -name '*.txt' -type f",
          rc == 0 and found == {b"tools/a.txt", b"tools/sub/b.txt"},
          "rc=%d out=%r err=%r" % (rc, out[-300:], err[-200:]))

    rc, out, err = run_ssh("demo", "ln tools/a.txt tools/hard.txt", extra=KEY_OPTS)
    check("ln creates a hard link",
          rc == 0 and b"ln: " not in out and b"ln: " not in err,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "stat tools/hard.txt", extra=KEY_OPTS)
    check("hard link increments nlink", rc == 0 and b"nlink=2" in out,
          "rc=%d out=%r err=%r" % (rc, out[-250:], err[-200:]))
    rc, out, err = run_ssh("demo", "ln -s /home/demo/tools/a.txt tools/sym.txt", extra=KEY_OPTS)
    rc, out, err = run_ssh("demo", "readlink tools/sym.txt", extra=KEY_OPTS)
    check("ln -s and readlink",
          rc == 0 and text_lines(out) == [b"/home/demo/tools/a.txt"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    run_ssh("demo", "echo a:b:c > tools/fields.txt", extra=KEY_OPTS)
    rc, out, err = run_ssh("demo", "cut -d : -f 1,3 tools/fields.txt", extra=KEY_OPTS)
    check("cut -d : -f 1,3", rc == 0 and text_lines(out) == [b"a:c"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "echo hello | tr a-z A-Z", extra=KEY_OPTS)
    check("tr a-z A-Z", rc == 0 and text_lines(out) == [b"HELLO"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "xxd tools/a.txt", extra=KEY_OPTS)
    check("xxd hex dump", rc == 0 and b"00000000:" in out and b"61 6c 70 68 61" in out,
          "rc=%d out=%r err=%r" % (rc, out[-250:], err[-200:]))
    rc, out, err = run_ssh("demo", "seq 3", extra=KEY_OPTS)
    check("seq 3", rc == 0 and text_lines(out) == [b"1", b"2", b"3"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "basename /a/b/c.txt", extra=KEY_OPTS)
    check("basename", rc == 0 and text_lines(out) == [b"c.txt"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "dirname /a/b/c.txt", extra=KEY_OPTS)
    check("dirname", rc == 0 and text_lines(out) == [b"/a/b"],
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))

    # ---- parallel SFTP upload stress (FS locking) ----
    print("== parallel SFTP stress (4 sessions x 8 files, verify after reboot)")
    time.sleep(4.0)   # allow sshd workers from previous session tests to exit
    rc, out, err = run_client(["sftp", "-b", "-"] + tool_opts + ["demo@127.0.0.1"],
                              b"mkdir /home/demo/fsstress\n", timeout=60)
    check("fsstress: create remote dir", rc == 0, "rc=%d err=%r" % (rc, err[-200:]))
    time.sleep(3.0)   # let the mkdir session's sshd worker exit (MaxSessions=4)

    def sftp_stress_wave(worker_ids):
        procs = []
        for w in worker_ids:
            cmds = []
            for i in range(8):
                sname = "w%d_f%02d.bin" % (w, i)
                cmds.append("put %s /home/demo/fsstress/%s" % (
                    os.path.join(stress_local_dir, sname), sname))
            sp = subprocess.Popen(["sftp", "-b", "-"] + tool_opts + ["demo@127.0.0.1"],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE)
            sp.stdin.write(("\n".join(cmds) + "\n").encode())
            sp.stdin.close()
            procs.append((w, sp))
        fails = []
        for w, sp in procs:
            try:
                sout, serr = sp.communicate(timeout=180)
            except subprocess.TimeoutExpired:
                sp.kill()
                sout, serr = sp.communicate()
            if sp.returncode != 0:
                fails.append((w, sp.returncode, serr[-200:]))
        return fails

    stress_fail = sftp_stress_wave(list(range(4)))
    if stress_fail:
        # A worker may still be counted against MaxSessions=4 for a moment;
        # retry only the failed SFTP sessions once after the others finish.
        time.sleep(4.0)
        stress_fail = sftp_stress_wave([w for w, _, _ in stress_fail])
    check("4 parallel sftp uploads (32 files)", not stress_fail, repr(stress_fail))
    time.sleep(1.0)

    # ---- host key persistence across reboot ----
    print("== host key persistence")
    ks = subprocess.run(["ssh-keyscan", "-p", str(PORT), "-t", "ed25519", "127.0.0.1"],
                        stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                        stderr=subprocess.DEVNULL, timeout=30)
    hostkey1 = ks.stdout.decode("utf-8", "replace").strip()
    check("ssh-keyscan got host key", "ssh-ed25519" in hostkey1, hostkey1)
    stop_qemu()
    boot_and_login()
    stress_out_dir = os.path.join(TMP, "fsstress-out")
    os.makedirs(stress_out_dir, exist_ok=True)
    get_cmds = ["get /home/demo/fsstress/%s %s" % (n, os.path.join(stress_out_dir, n))
                for n in sorted(stress_expected)]
    rc, out, err = run_client(["sftp", "-b", "-"] + tool_opts + ["demo@127.0.0.1"],
                              ("\n".join(get_cmds) + "\n").encode(), timeout=180)
    stress_ok = 0
    for n, want in stress_expected.items():
        p = os.path.join(stress_out_dir, n)
        if os.path.exists(p) and open(p, "rb").read() == want:
            stress_ok += 1
    check("32 fsstress files intact after reboot", rc == 0 and stress_ok == len(stress_expected),
          "rc=%d ok=%d/%d err=%r" % (rc, stress_ok, len(stress_expected), err[-200:]))
    ks = subprocess.run(["ssh-keyscan", "-p", str(PORT), "-t", "ed25519", "127.0.0.1"],
                        stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                        stderr=subprocess.DEVNULL, timeout=30)
    hostkey2 = ks.stdout.decode("utf-8", "replace").strip()
    check("host key is stable across reboot", hostkey1 == hostkey2 and bool(hostkey1),
          "%r != %r" % (hostkey1, hostkey2))

    # ---- scripting shell: variables, quotes, status, control, glob, scripts ----
    print("== scripting shell (variables, quotes, &&/||, glob, scripts, LANG)")
    rc, out, err = run_ssh("demo", "mkdir -p scripttest", extra=KEY_OPTS)
    run_ssh("demo", "echo one > scripttest/a.txt", extra=KEY_OPTS)
    run_ssh("demo", "echo two > scripttest/b.txt", extra=KEY_OPTS)
    run_ssh("demo", "echo log > scripttest/c.log", extra=KEY_OPTS)
    rc, out, err = run_ssh(
        "demo",
        "name=Knit; echo \"hi $name\"; false || echo fallback; true && echo yes; "
        "false; echo status=$?",
        extra=KEY_OPTS, timeout=60)
    lines = set(text_lines(out))
    check("variables, quoting and &&/||/$?",
          rc == 0 and lines == {b"hi Knit", b"fallback", b"yes", b"status=1"},
          "rc=%d out=%r err=%r" % (rc, out[-400:], err[-200:]))

    rc, out, err = run_ssh(
        "demo", "echo 'a b'; echo \"c d\"; echo hi # comment; echo nope",
        extra=KEY_OPTS, timeout=60)
    check("quotes and # comments",
          rc == 0 and text_lines(out) == [b"a b", b"c d", b"hi"],
          "rc=%d out=%r err=%r" % (rc, out[-300:], err[-200:]))

    rc, out, err = run_ssh("demo", "cd scripttest; echo *.txt", extra=KEY_OPTS, timeout=60)
    check("glob in current directory",
          rc == 0 and set(out.split()) == {b"a.txt", b"b.txt"},
          "rc=%d out=%r err=%r" % (rc, out[-300:], err[-200:]))

    run_ssh("demo", "echo 'name=world' > scripttest/demo.sh", extra=KEY_OPTS)
    run_ssh("demo", "echo 'echo \"hello $name\"' >> scripttest/demo.sh", extra=KEY_OPTS)
    run_ssh("demo", "echo 'false' >> scripttest/demo.sh", extra=KEY_OPTS)
    run_ssh("demo", "echo 'echo status=$?' >> scripttest/demo.sh", extra=KEY_OPTS)
    run_ssh("demo", "echo 'false || echo fallback' >> scripttest/demo.sh", extra=KEY_OPTS)
    run_ssh("demo", "echo 'exit 3' >> scripttest/demo.sh", extra=KEY_OPTS)
    rc, out, err = run_ssh("demo", "sh scripttest/demo.sh; echo rc=$?", extra=KEY_OPTS, timeout=60)
    check("script file: variables, status, ||, exit code",
          rc == 0 and text_lines(out) == [b"hello world", b"status=1", b"fallback", b"rc=3"],
          "rc=%d out=%r err=%r" % (rc, out[-400:], err[-200:]))

    rc, out, err = run_ssh(
        "demo", "test -f scripttest/a.txt && echo file-ok; "
        "[ -d scripttest ] && echo dir-ok; sh -c 'exit 7'; echo $?",
        extra=KEY_OPTS, timeout=60)
    check("test/[ builtins and child exit status",
          rc == 0 and set(text_lines(out)) == {b"file-ok", b"dir-ok", b"7"},
          "rc=%d out=%r err=%r" % (rc, out[-300:], err[-200:]))

    rc, out, err = run_ssh("demo", "LANG=ru; rm /home/demo/no-such-file", extra=KEY_OPTS, timeout=60)
    check("LANG=ru localises shell messages",
          rc == 0 and "ошибка".encode("utf-8") in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "LANG=ru; mkdir", extra=KEY_OPTS, timeout=60)
    check("LANG=ru localises utility usage",
          rc in (0, 1) and "использование: mkdir".encode("utf-8") in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "LANG=en; mkdir", extra=KEY_OPTS, timeout=60)
    check("LANG=en selects English utility usage",
          rc in (0, 1) and b"usage: mkdir" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    rc, out, err = run_ssh("demo", "LANG=en; help", extra=KEY_OPTS, timeout=60)
    check("LANG=en selects English help in-session",
          rc == 0 and b"KnitOS user shell" in out and
          b"=== Commands (help / ?) ===" in out and b"===" in out,
          "rc=%d out=%r" % (rc, out[-300:]))
    rc, out, err = run_ssh("demo", "LANG=ru; help", extra=KEY_OPTS, timeout=60)
    check("LANG=ru selects Russian help in-session",
          rc == 0 and "Оболочка пользователя KnitOS".encode("utf-8") in out and
          "=== Команды (help / ?) ===".encode("utf-8") in out,
          "rc=%d out=%r" % (rc, out[-300:]))
    # UTF-8 line editing in the interactive shell (PTY). TCG can occasionally
    # stall a fresh session, so repeat the whole interaction once.
    ok_bp = ok_ld = False
    last_text = b""
    for attempt in range(2):
        s = Interactive("demo", extra=KEY_OPTS)
        try:
            if not s.wait_for(b"demo@knitos", 30):
                last_text = s.text()[-200:]
                continue
            s.buf.clear()
            s.send(b"version\xd0\x9f\x7f\n")
            ok_bp = s.wait_for(b"KnitOS", 20)
            if not ok_bp:
                last_text = s.text()[-200:]
                continue
            s.buf.clear()
            s.send(b"version\xd0\x9f\x1b[D\x1b[3~\n")
            ok_ld = s.wait_for(b"KnitOS", 20)
            last_text = s.text()[-200:]
            if ok_ld:
                break
        finally:
            s.close()
    check("shell UTF-8 backspace removes whole character", ok_bp,
          "text=%r" % last_text)
    check("shell UTF-8 left/delete in line editor", ok_ld,
          "text=%r" % last_text)
    # ---- package manager, config, service management ----
    print("== package manager, config, services")
    pkg_script = (
        "mkdir -p /pkg/repo /usr/bin; "
        "cp /tmp/hello.elf /pkg/repo/hello2.pkg; "
        "H=$(sha256sum /pkg/repo/hello2.pkg | cut -d' ' -f1); "
        "echo \"hello2 1.0 $H Hello package\" > /pkg/repo/index; "
        "pkg list; pkg verify; pkg install hello2; hello2; "
        "pkg info hello2; pkg installed; pkg remove hello2; pkg installed"
    )
    pkg_ok = False
    time.sleep(2)
    for attempt in range(3):
        rc, out, err = run_ssh("root", pkg_script, extra=KEY_OPTS, timeout=90)
        pkg_lines = text_lines(out)
        pkg_ok = (rc == 0 and b"hello2 1.0" in pkg_lines and
                  b"verified 1 package(s), 0 error(s)" in pkg_lines and
                  b"installed hello2 1.0" in pkg_lines and
                  b"Hello from user mode!" in pkg_lines and
                  b"installed: yes 1.0" in pkg_lines and
                  b"removed hello2" in pkg_lines)
        if pkg_ok:
            break
    check("pkg lists/verifies/installs/removes local package", pkg_ok,
          "rc=%d out=%r err=%r" % (rc, out[-600:], err[-200:]))
    rc, out, err = run_ssh(
        "root",
        "echo 'a=1' > /tmp/c.conf; echo 'b=2' >> /tmp/c.conf; "
        "config set /tmp/c.conf a 9; config get /tmp/c.conf a; "
        "config list /tmp/c.conf; config unset /tmp/c.conf b; "
        "config list /tmp/c.conf; systemctl list",
        extra=KEY_OPTS, timeout=60)
    cfg_lines = text_lines(out)
    check("config edits KEY=VALUE and systemctl lists services",
          rc == 0 and b"a=9" in cfg_lines and b"b=2" in cfg_lines and
          b"a=9" in cfg_lines and any(b"UNIT" in x for x in cfg_lines) and
          b"sshd" in out and b"httpd" in out,
          "rc=%d out=%r err=%r" % (rc, out[-500:], err[-200:]))

    # ---- Shell 2.0: control flow, functions, env, substitution, globbing ----
    print("== Shell 2.0")
    sh2 = (
        "if [ 1 = 1 ]; then echo IF_OK; else echo IF_BAD; fi; "
        "if false; then echo BAD; elif true; then echo ELIF_OK; else echo BAD; fi; "
        "for i in 1 2 3; do echo F$i; done; "
        "i=0; while [ $i -lt 3 ]; do echo W$i; i=$((i+1)); done; "
        "f() { echo FN-$1-$#; return 7; }; f a b; echo FRET=$?; "
        "echo SUB=$(echo hi); export EX=yes; env; sh -c 'echo CHILD=$EX'; "
        "unset EX; sh -c 'echo UNSET=$EX'; "
        "sh -c 'echo POS=$0:$1:$2:$#' NAME A B; "
        "echo 'echo SOURCED=$1' > /tmp/s2.sh; . /tmp/s2.sh z; "
        "mkdir -p /tmp/s2d; touch /tmp/s2d/a.txt; touch /tmp/s2d/b.txt; "
        "echo GLOB /tmp/s2d/*.txt"
    )
    rc, out, err = run_ssh("demo", sh2, extra=KEY_OPTS, timeout=90)
    lines2 = text_lines(out)
    check("Shell 2.0 if/elif/for/while",
          rc == 0 and b"IF_OK" in lines2 and b"ELIF_OK" in lines2 and
          [x for x in lines2 if x in (b"F1", b"F2", b"F3")] == [b"F1", b"F2", b"F3"] and
          [x for x in lines2 if x in (b"W0", b"W1", b"W2")] == [b"W0", b"W1", b"W2"],
          "rc=%d out=%r err=%r" % (rc, out[-500:], err[-200:]))
    check("Shell 2.0 functions, return, substitution",
          b"FN-a-2" in lines2 and b"FRET=7" in lines2 and b"SUB=hi" in lines2,
          "out=%r" % out[-500:])
    check("Shell 2.0 export/environment and positional params",
          b"EX=yes" in lines2 and b"CHILD=yes" in lines2 and
          b"UNSET=" in lines2 and b"POS=NAME:A:B:2" in lines2,
          "out=%r" % out[-500:])
    check("Shell 2.0 source and path globbing",
          b"SOURCED=z" in lines2 and
          any(x.startswith(b"GLOB ") and b"/tmp/s2d/a.txt" in x and b"/tmp/s2d/b.txt" in x
              for x in lines2),
          "out=%r" % out[-500:])
    # restore the global state used by later sshd.conf tests
    run_ssh("root", "lang en", extra=KEY_OPTS)

    # ---- /etc/ssh/sshd.conf + systemctl restart sshd ----
    print("== sshd.conf: Port 2222, PasswordAuthentication no, PermitRootLogin no, MaxSessions 1, Banner")
    serial_cmd("mkdir /etc/ssh", "Directory created", label="mkdir /etc/ssh")
    cfg = ("write /etc/ssh/sshd.conf Port 2222\\nPasswordAuthentication no\\n"
           "MaxSessions 1\\nPermitRootLogin no\\nBanner Hi")
    serial_cmd(cfg, "File created", label="write sshd.conf (with \\n escapes)")
    serial_cmd("systemctl restart sshd", ": ok", label="systemctl restart sshd")
    time.sleep(2)
    rc, out, err = run_ssh("demo", "id", extra=KEY_OPTS, port=HOST_CFG_PORT)
    check("publickey on configured port 2222", rc == 0 and b"uid=1000(demo)" in out,
          "rc=%d out=%r err=%r" % (rc, out[-200:], err[-200:]))
    time.sleep(1.5)
    rc, out, err = run_ssh("demo", "id", askpass=askpass_demo,
                           extra=PASSWORD_OPTS, port=HOST_CFG_PORT)
    check("PasswordAuthentication no enforced",
          rc != 0 and b"too many sessions" not in err, "rc=%d err=%r" % (rc, err[-200:]))
    time.sleep(1.5)
    rc, out, err = run_ssh("root", "id", extra=KEY_OPTS, port=HOST_CFG_PORT)
    check("PermitRootLogin no enforced",
          rc != 0 and b"too many sessions" not in err, "rc=%d err=%r" % (rc, err[-200:]))
    time.sleep(1.5)
    rc, out, err = run_ssh("demo", "id",
                           extra=["-o", "LogLevel=INFO"] + KEY_OPTS, port=HOST_CFG_PORT)
    check("Banner shown", (b"Hi" in err or b"Hi" in out) and b"too many sessions" not in err,
          "out=%r err=%r" % (out[-200:], err[-200:]))
    time.sleep(1.5)
    s1 = Interactive("demo", extra=KEY_OPTS, port=HOST_CFG_PORT)
    ready = s1.wait_for(b"demo@knitos", 20)
    check("interactive session on 2222 ready", ready, s1.text()[-200:].decode("utf-8", "replace"))
    if ready:
        rc, out, err = run_ssh("demo", "id", extra=KEY_OPTS, timeout=25, port=HOST_CFG_PORT)
        check("MaxSessions 1 rejects second session",
              rc != 0 and b"uid=" not in out and b"too many sessions" in err,
              "rc=%d out=%r err=%r" % (rc, out[-100:], err[-200:]))
        s1.send(b"id\n")
        alive = s1.wait_for(b"uid=1000(demo)", 15)
        check("first session survives rejected second one", alive,
              s1.text()[-200:].decode("utf-8", "replace"))
    s1.close()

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
