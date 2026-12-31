<div align="center">

# KnitOS

**A from-scratch 32-bit x86 hobby operating system** — GRUB Multiboot2 boot, a custom on-disk filesystem, storage & network drivers, user accounts with permissions, and an interactive multi-session shell.

[![CI](https://github.com/Differin3/KnitOS/actions/workflows/c-cpp.yml/badge.svg)](https://github.com/Differin3/KnitOS/actions/workflows/c-cpp.yml)
[![License: GPL-3.0](https://img.shields.io/badge/License-GPL--3.0-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/platform-i686%20(x86)-lightgrey.svg)](#requirements)
[![Version](https://img.shields.io/badge/version-0.13.0-informational.svg)](#)

**English · [Русский](README.ru.md)**

</div>

---

## Table of contents

- [Overview](#overview)
- [Features](#features)
- [Architecture](#architecture)
- [Requirements](#requirements)
- [Build](#build)
- [Run in QEMU](#run-in-qemu)
- [Install to disk](#install-to-disk)
- [First boot & login](#first-boot--login)
- [Shell reference](#shell-reference)
- [Publishing a website](#publishing-a-website)
- [Testing & CI](#testing--ci)
- [Documentation](#documentation)
- [License](#license)

---

## Overview

KnitOS is a monolithic **32-bit x86** kernel that boots via **GRUB Multiboot2** and runs entirely from scratch — no libc, no external runtime. It ships its own bootloader glue, interrupt/IDT setup, paging, scheduler, VGA/framebuffer console, block-storage stack (ATA / AHCI / NVMe), a custom **MOS** filesystem with journaling, a full **TCP/IP** stack, and a POSIX-flavoured shell.

It targets both **VGA text mode** and **framebuffer** consoles, runs in QEMU, and can be exercised over a **serial console** (`COM1`) — which makes it easy to script and test.

```
KnitOS 0.13.0 (dev-disk-AHCI-PCI)
```

## Features

<table>
<tr><td valign="top" width="50%">

**Kernel & core**
- Multiboot2 boot, 32-bit protected mode
- IDT, PIC, PIT (100 Hz), ACPI (S5 + reset), RTC
- Paging, heap, kernel threads
- Round-robin scheduler with user (ring-3) tasks
- Ring-3 isolation + safe syscall buffers
- Freestanding string/memory library

**Storage & filesystem**
- Legacy ATA (PIO), AHCI (SATA), NVMe drivers
- `disk_manager` — probing + controller selection
- **MOS** filesystem: inodes, extents, dirents, journal
- Symlinks, xattrs, VFS layer, fd API
- RAMFS (`/tmp`), mount points

</td><td valign="top" width="50%">

**Networking**
- Ethernet, ARP, IPv4 (with reassembly), ICMP
- UDP, TCP (connections + retransmit timers)
- DHCP client, DNS resolver
- Sockets API + TCP/UDP echo servers
- HTTP/1.1 server (`/www`, Keep-Alive) & client; boot service `httpd` (:8080) serves `/www` static files, and `/www` is writable by `demo` (SFTP/`nano`)
- SSHv2 server `sshd` on `:22` — curve25519-sha256 + strict KEX, Ed25519 host key, chacha20-poly1305, password (PBKDF2) and `ssh-ed25519` public-key auth, parallel sessions (fork per connection, `MaxSessions`), `/etc/ssh/sshd.conf`, `sshkey` key management, SFTP subsystem (`sftp` / `scp` in SFTP mode)
- `ping`, `traceroute`, `tcpdump`, `ifconfig`

**Users, security & shell**
- W^X userland: code/rodata are read-only, data/stack live in a separate 4 MiB page directory entry and are non-executable via a 12 MiB user CS limit; ELF loader rejects RWX segments
- User accounts (`/etc/passwd`, `/etc/shadow`, `/etc/group`)
- Salted password hashing, login screen at boot
- POSIX-style permissions (owner/group/other)
- `chmod`, `chown`, `chgrp`, `su`, `useradd`, `userdel`
- Independent shell **sessions**
- Line editor: history, Tab-completion, cursor movement
- User-space CLI tools over SSH: `ls [-l] [-a] [path...]` (sorted, hidden files only with `-a`), `grep [-i] [-n] [-v]`, `rmdir`, full-screen `nano` editor (`^O`/`^S` save, `^X` exit), `sshkey`, plus native coreutils (`mkdir`, `cp`, `mv`, `stat`, `chmod`, `chown`, `head`, `tail`, `wc`, `sort`, `uniq`, `tee`, `base64`, `sha256sum`) and shell pipelines/redirection (`|`, `<`, `>`, `>>`)
- Archives & compression: `tar` (ustar create/list/extract, `-C`), `gzip`/`gunzip`/`zcat`, `zip`/`unzip`; raw DEFLATE/INFLATE comes from a small vendored **miniz** core (small utilities still link only the needed compressor or decompressor half per ELF)
- **Lua 5.4.8** (`lua.elf`): full core + base/table/string/math/utf8/coroutine/io/os/debug, plus CGI scripts `*.lua` under `/www` served by `httpd` with `QUERY_STRING` and CGI/1.1 environment
- **HTTPS**: `httpd` also listens on **8443** with TLS 1.3 (ChaCha20-Poly1305, X25519, self-signed Ed25519 certificate `CN=knitos.local`); static files and Lua CGI work over TLS
- **Default site**: `/www/index.html` is a self-contained KnitOS landing page (dark theme, capabilities, terminal mockup, SSH/CGI and architecture sections), served over both HTTP and HTTPS
- Search, links and text tools: `find [-name] [-type]`, `ln [-s]`, `readlink`, `cut`, `tr`, `xxd`, `seq`, `basename`, `dirname`; the `symlink`/`readlink` syscalls were added for them
- Russian is a first-class documentation language: policy, terminology and the architecture guide are maintained in Russian and English on equal terms — see [docs/LANGUAGE_POLICY.md](docs/LANGUAGE_POLICY.md) and [docs/ARCHITECTURE.ru.md](docs/ARCHITECTURE.ru.md)
- Cyrillic in the local console: Terminus 8x16 font (Latin, Cyrillic, punctuation), a UTF-8 decoder in the terminal, framebuffer rendering and VGA plane-2 font loading; `cat` of a UTF-8 file renders Russian. **Alt+Shift switches the US/Russian keyboard layout** (ЙЦУКЕН/JCUKEN layout, UTF-8 input; special key codes moved out of the UTF-8 byte range)
- Runtime language: `/etc/locale` (`en`/`ru`) and `lang [en|ru]`; kernel and user-shell `help` default to Russian when the file is absent and `lang en` switches to English, while command names, flags and the API stay English. Help output is no longer truncated (8 KiB buffer); `LANG=en|ru` overrides the shell language per session
- Scripting shell: `NAME=value`, `$NAME`, `${NAME}`, `$?`, `'...'`/`"..."` quoting, `#` comments, `;`, `&&`, `||`, `|`, `<`/`>`/`>>`, `*.txt` globbing, script files (`sh script`), and new builtins `true`, `false`, `sleep`, `test`/`[`; kernel child exit codes propagate as shell `$?`

</td></tr>
</table>

## Architecture

| Layer | Location | Notes |
|-------|----------|-------|
| Boot | `boot/` | Multiboot2 entry, IDT stubs; userland is an initramfs module (`boot/user.img`) |
| Core kernel | `kernel/` | Main, scheduler, syscalls, VFS, MOS FS |
| Drivers | `kernel/drivers/` | video, input, timer, power, PCI, storage, network |
| User programs | `user/` | Freestanding ELF binaries (`hello`, `demo2/3`, `launcher`) |
| Docs | `docs/` | Driver manager, kernel API, syscall API, network tests |

## Requirements

Build and run on **Linux or WSL**:

- `nasm`
- `gcc` / `g++` with 32-bit multilib (`gcc-multilib`, `g++-multilib`)
- `binutils` (`ld`)
- `python3` (packs `user/*.elf` into `iso/boot/user.img`)
- `e2fsprogs` (`mke2fs -d`, for the disk installer)
- `grub-pc-bin` / `grub-common` (`grub-mkrescue`, `grub-mkimage`) and `xorriso`
- `qemu-system-i386` (for testing)

```bash
# Debian / Ubuntu
sudo apt install nasm gcc-multilib g++-multilib binutils python3 e2fsprogs grub-pc-bin xorriso qemu-system-x86
```

## Build

```bash
make            # build myos.iso
make check      # build + verify artifacts
make clean
```

On Windows, from the project folder:

```bat
build.bat
```

**Output:** `myos.iso`, `iso/boot/kernel.bin`, and `iso/boot/user.img`.

User programs (`user/*.elf`) are packed by `tools/pack_user.py` into an initramfs module (`iso/boot/user.img`). GRUB loads it with `module2`, and the kernel extracts it to `/tmp` at boot; the kernel image itself no longer contains user ELFs.

```bash
make install-disk # build dist/knitos-<version>-x86.img
make release      # build + dist/knitos-<version>-{x86.iso,x86.img,kernel.bin,user.img} + SHA256SUMS
```

CI runs `ci-smoke` at 128 MB and 512 MB (override with `MEM_MB=...`), `ssh-smoke` at 256 MB and `install-smoke`.

## Run in QEMU

```bash
qemu-system-i386 -cdrom myos.iso
```

With user networking (RTL8139 — needed for DHCP / ping / DNS / HTTP):

```bash
mkdir -p logs
qemu-system-i386 -cdrom myos.iso \
  -netdev user,id=net0 -device rtl8139,netdev=net0 \
  -serial file:logs/qemu-serial.log
```

With an AHCI (SATA) disk for persistent storage:

```bash
qemu-system-i386 -cdrom myos.iso \
  -drive file=myos.img,if=none,format=raw,id=disk0 \
  -device ich9-ahci,id=ahci0 -device ide-hd,drive=disk0,bus=ahci0.0 \
  -netdev user,id=net0 -device rtl8139,netdev=net0 \
  -serial file:logs/qemu-serial.log
```

Legacy IDE instead of AHCI:

```bash
qemu-system-i386 -cdrom myos.iso -drive file=myos.img,if=ide,index=0,media=disk \
  -netdev user,id=net0 -device rtl8139,netdev=net0 -serial file:logs/qemu-serial.log
```

Serial output is mirrored to `logs/qemu-serial.log` (boot banner, shell commands, driver events, network traces).

> **Windows helpers:** `run-qemu.bat`, `run-qemu-ahci.bat`, `run-qemu-ide.bat`, `view-log.bat`.

## Install to disk

`make install-disk` (or `make release`) creates `dist/knitos-<version>-x86.img`, a
BIOS-bootable disk image. Layout:

- MBR with GRUB `boot.img`/`core.img` (sectors 1..2047 are the GRUB gap);
- partition 1 (ext2, from LBA 2048): `/boot/kernel.bin`, `/boot/user.img`,
  `/boot/grub/grub.cfg` and GRUB modules;
- partition 2 (MBR type `0x7F`): raw MOS filesystem, formatted on first boot.

The kernel detects the `0x7F` partition in `fs_init()` and uses it through a
sector offset; disks without MBR keep the old whole-disk layout. Boot the
image directly (no ISO):

```bash
qemu-system-i386 -m 256 -display none -serial stdio -boot c \
  -drive file=dist/knitos-0.13.0-x86.img,if=none,format=raw,id=disk0 \
  -device ich9-ahci,id=ahci0 -device ide-hd,drive=disk0,bus=ahci0.0 \
  -netdev user,id=net0 -device rtl8139,netdev=net0
```

On Proxmox attach the `.img` as a SATA disk and set it as the boot device.
`tests/install-smoke.sh` checks GRUB boot, first-boot formatting and data
persistence across a reboot.

## First boot & login

On startup KnitOS presents a login screen:

```
KnitOS login: _
```

| Account | UID | Password |
|---------|-----|----------|
| `root`  | 0   | *(empty — press Enter)* |
| `demo`  | 1000| `demo` |

Set a root password any time with `passwd root`. Note that the SSH server
rejects empty passwords over the network, so `root` can log in over SSH only
after a password is set (or an `ssh-ed25519` key is added to
`/root/.ssh/authorized_keys`; see [docs/SSH.md](docs/SSH.md)). After login the prompt shows the current user:

```
root > _
demo > _
```

## Shell reference

### Userland shell & coreutils

The user shell runs pipelines (`|`), supports `<`, `>` and `>>` redirection,
and looks up commands in `/tmp`, `/bin` and `/usr/bin` (`name.elf` or plain
`name`). Builtins run first, then a userland ELF, then the kernel console
command with the same name; for example `mkdir`, `cp` and `stat` therefore use
the userland utilities below and work in pipelines.

| Command | Description |
|---------|-------------|
| `mkdir [-p] dir...` | Create directories (parents with `-p`) |
| `cp src dst` | Copy a file; an existing directory destination gets `dst/basename(src)` |
| `mv src dst` | Rename/move a file (copy+unlink fallback on filesystems without rename) |
| `stat file...` | Size, mode, uid/gid, hard-link count and flags |
| `chmod MODE file...` | Change permission bits (octal, e.g. `600`) |
| `chown UID[:GID] file...` | Change owner and group (numeric IDs) |
| `head [-n N] [file...]` | First N lines (default 10) |
| `tail [-n N] [file...]` | Last N lines (inputs up to 200 KiB) |
| `wc [-l] [-w] [-c] [file...]` | Lines, words, bytes |
| `sort [-r] [-u] [file...]` | Sort lines lexicographically; reverse / unique |
| `uniq [-c] [file]` | Collapse adjacent duplicate lines |
| `tee [-a] file...` | Copy stdin to stdout and to files |
| `base64 [-d] [file]` | Base64 encode/decode |
| `sha256sum [file...]` | SHA-256 in hex (streaming) |
| `lang [en\|ru]` | Show or set the system help language (`/etc/locale`; root writes it) |

`cp` is non-recursive; `tail`, `sort`, `uniq` and `base64` read at most
200 KiB. Userland binaries are separate freestanding ELFs packed into
`boot/user.img`.

### Search, links and text tools

| Command | Description |
|---------|-------------|
| `find [path...] [-name PATTERN] [-type f\|d]` | Recursively list matching paths (`*`/`?` patterns) |
| `ln [-s] target link` | Hard link, or symbolic link (`-s`; target is resolved to an absolute path) |
| `readlink link` | Print a symbolic-link target |
| `cut -d DELIM -f LIST [file]` | Select fields; `LIST` supports `1,3` and `2-4` |
| `tr [-d] [-s] SET1 [SET2]` | Translate bytes (`a-z A-Z`), delete (`-d`), squeeze (`-s`) |
| `xxd [file]` | Hex + ASCII dump (no reverse mode) |
| `seq [first [step]] last` | Integer sequence |
| `basename path` / `dirname path` | Base name / directory part |

### Archives, compression and the 32 KiB limit

| Command | Description |
|---------|-------------|
| `tar cf archive [-C dir] paths...` | Create an uncompressed ustar archive; `-` writes to stdout |
| `tar tf archive` / `tar xf archive [-C dir]` | List / extract; `-` reads from stdin |
| `gzip [-c] [-k] [-1..-9] [file...]` | Compress gzip member (file → `file.gz`; `-c`/no file → stdout) |
| `gunzip [-c] [-k] [file.gz...]` | Decompress (file.gz → file; `-c`/no file → stdout) |
| `zcat file.gz` | Decompress to stdout |
| `zip [-r] archive.zip files...` | Create a ZIP (directories recurse, deflate + data descriptors) |
| `unzip [-l] [-d dir] archive.zip` | List or extract a stored/deflated ZIP |

`tar` itself does not compress; use the shell pipes for tarballs:

```sh
tar cf - dir | gzip > dir.tar.gz
gunzip < dir.tar.gz | tar xf -
```

`tar` stores regular files and directories (symlinks and extended/PAX
metadata are skipped); `gunzip` handles one gzip member and verifies CRC and
ISIZE; `unzip` supports stored and deflated entries, not encryption or
ZIP64. Paths extracted by `tar`/`unzip` are sanitized (absolute paths and
`..` components are rejected). RAMFS now allows files up to 512 KiB (dynamic
allocation), so the embedded Lua runtime fits; small utilities still keep
their ELFs under 32 KiB and link only the compressor or decompressor half.

### System & sessions

| Command | Description |
|---------|-------------|
| `help` / `?` | List all commands |
| `version` | Kernel name, version, build |
| `date` / `setdate` / `settime` | RTC time |
| `ps` / `kill <pid>` | Tasks |
| `reboot` / `shutdown` / `poweroff` | Power control |
| `acpi` | ACPI tables / S5 info |
| `sessions` | List console sessions |
| `newsession <name>` | Create an independent session |
| `session <n>` | Switch to session *n* |
| `clear` / `echo` / `log [off\|err\|info\|debug]` | Console & logging |

### Filesystem

| Command | Description |
|---------|-------------|
| `ls [-l] [-a] [path]` | List directory |
| `cd` / `pwd` | Change / print directory |
| `cat <file>` / `write <file> <text>` | Read / create file |
| `rm [-r] <path>` / `cp` / `mv` / `ln [-s]` | File operations |
| `mkdir [-p]` / `touch` / `stat` / `du` / `df` | Directory & metadata |
| `nano <file>` | Full-screen editor (`^O` save, `^X` exit) |
| `find [path] [-name P] [-type f\|d]` | Search |
| `disk` / `mount` / `fsck` / `sync` | Storage |

### Users & permissions

| Command | Description |
|---------|-------------|
| `login [user]` / `logout` | Session login / logout |
| `whoami` / `id` / `users` / `groups [user]` | Identity |
| `useradd <name> [uid]` | Create user (+ home dir) |
| `userdel <name>` | Delete user |
| `usermod <name> [newname] [uid] [gid]` | Modify user |
| `passwd [user]` | Set password (hidden input) |
| `groupadd <name> [gid]` | Create group |
| `su [user]` | Switch user |
| `chmod <mode> <path>` / `chown <uid>` / `chgrp <gid>` | Permissions |

### Networking

| Command | Description |
|---------|-------------|
| `network` / `ifconfig` | Interface status |
| `dhcp` / `network static <ip> [gw] [dns] [mask]` | Configure IP |
| `ping <host> [count]` | ICMP echo |
| `traceroute <host>` | ICMP TTL path trace |
| `tcpdump [count] [tcp\|udp\|icmp\|ip] [port N] [host IP]` | Capture frames |
| `dns` / `dns <host>` | DNS server / resolve |
| `arp` / `route [ip]` / `netstat` / `ports` | Tables |
| `udp` / `tcp` / `udplisten` / `tcp listen` | Send / listen |
| `httpserver [port] [max]` | HTTP/1.1 static server |
| `httpget <host> [path]` | HTTP client |
| `socktest tcp\|udp <port>` | Socket API echo test |

**Keyboard:** `Up`/`Down` history · `Tab` completion (2× list, 3× cycle) · `Left`/`Right`/`Home`/`End` cursor · `Ctrl+C` cancel · `Ctrl+L` clear.

## Publishing a website

The boot service `httpd` serves static files from `/www` on port 8080. `/www`
is owned by `demo`, so the normal user can publish pages over SFTP/`scp` or
edit them with `nano /www/index.html`.

A template must be **built before upload**. Source-only templates (for example
SCSS/Sass/TypeScript projects such as Cruip "Solid") need their compile step
on the development machine (`npm install` / `npm run build`); upload the
resulting `index.html` together with its compiled assets (`dist/css`,
`dist/js`, `dist/images`, `dist/fonts`, …) and keep the directory structure.
KnitOS `httpd` only serves existing files — it has no build step and no
directory listing.

```bash
# from the directory containing the BUILT site (index.html + dist/)
scp -P 22 -r ./index.html ./dist demo@<guest-ip>:/www/
curl -I http://<guest-ip>:8080/
```

If the page shows raw text such as `// Font-size + Line-height ...` or
`@mixin ...`, the file uploaded as `index.html` is an SCSS source, not HTML.
Check with `curl http://<guest-ip>:8080/ | head`; local references such as
`dist/css/style.css` must exist under `/www/dist/`. MIME types include HTML,
CSS, JS, JSON, SVG, images, WOFF2/WOFF/TTF/OTF fonts, WebAssembly and video.

## Testing & CI

Continuous integration builds the kernel and ISO on every push / pull request using the workflow in [`.github/workflows/c-cpp.yml`](.github/workflows/c-cpp.yml):

```bash
make clean && make -j"$(nproc)"     # clean build
make check                          # verify kernel.bin + myos.iso
```

The built `myos.iso` is uploaded as a workflow artifact.

CI also **boots the ISO in QEMU** (headless, serial on stdio) and runs
[`tests/ci-smoke.sh`](tests/ci-smoke.sh): it logs in over the serial console, checks
the shell, the in-guest `autotest vga` / `autotest keyboard` / `autotest fs`,
the uid permission boundary (`runelf sectest`: ring3 → ring0 checks), and
password verification (PBKDF2):

```bash
tests/ci-smoke.sh              # build + run (needs qemu-system-i386, python3)
tests/ci-smoke.sh --skip-build # reuse the existing myos.iso
```

[`tests/ssh-smoke.sh`](tests/ssh-smoke.sh) boots the same ISO with user-mode
networking and checks the SSHv2 server with the host OpenSSH client: password
and public-key auth, legacy FNV→PBKDF2 migration, `sshkey` management,
rejected passwords/keys, the auth-attempt limit, parallel sessions, 64 KiB
`sftp`/`scp` transfers and remote file operations, publishing `/www` as `demo`
and fetching it from the boot `httpd` on :8080 (including nested CSS, SVG and
WOFF2 assets with correct Content-Type), user-shell tools (`ls -l`,
`grep`, `rmdir`, `date`, interactive `nano` edit/save through a PTY),
userland coreutils and shell redirection/pipelines, archive utilities
(`tar`/`gzip`/`gunzip`/`zcat`/`zip`/`unzip` incl. host-side validation),
search/link/text tools (`find`, `ln`, `readlink`, `cut`, `tr`, `xxd`, `seq`,
`basename`, `dirname`), shell scripting (variables, quotes, `&&`/`||`, `$?`,
globbing, script files, `test`/`[`), runtime language switching (`lang
ru`/`lang en`, per-session `LANG`, Russian help), an
interactive session idling for 70 s, loss-free 20 KB output, host-key
persistence across a reboot, and `sshd.conf` options (port, banner,
password/root toggles, `MaxSessions`)
(needs the OpenSSH client: `ssh`, `sftp`, `scp`, `ssh-keygen`):

```bash
tests/ssh-smoke.sh              # build + run
tests/ssh-smoke.sh --skip-build # reuse the existing myos.iso
```

On Windows there is a scripted end-to-end test (QEMU → serial → `autotest network` → HTTP):

```bat
tests\auto-test.bat
```

Logs: `logs/auto-test.log`, `logs/qemu-serial.log`. See [docs/NETWORK_TESTS.md](docs/NETWORK_TESTS.md).

## Documentation

- [Architecture guide](docs/ARCHITECTURE.md) ([по-русски](docs/ARCHITECTURE.ru.md))
- [Language policy](docs/LANGUAGE_POLICY.md) ([по-русски](docs/LANGUAGE_POLICY.ru.md))
- [Glossary](docs/GLOSSARY.md) ([по-русски](docs/GLOSSARY.ru.md))
- [MOS filesystem](docs/FS.md) ([по-русски](docs/FS.ru.md))
- [Driver manager](docs/DRIVER_MANAGER.md)
- [Kernel API](docs/KERNEL_API.md)
- [Syscall API](docs/SYSCALL_API.md)
- [Network tests](docs/NETWORK_TESTS.md)
- [SSH server](docs/SSH.md)

## License

Released under the **GNU General Public License v3.0** — see [LICENSE](LICENSE).
