# KnitOS architecture

This guide explains how KnitOS works and **why** it is built this way. It is
for someone who wants to understand the system, not just type commands. Terms
are in [GLOSSARY.md](GLOSSARY.md); the language rules are in
[LANGUAGE_POLICY.md](LANGUAGE_POLICY.md).

KnitOS is a monolithic 32-bit x86 kernel with a ring-3 userland. There is no
libc, dynamic linker or external runtime: the kernel, drivers, libk and the
utilities are written from scratch. This is a deliberate trade-off: the system
stays small and understandable, but pays for it with limits (32-bit address
space, a 32 KiB RAMFS file limit, an incomplete POSIX layer, no JIT).

## 1. Boot and system composition

1. GRUB loads the Multiboot2 kernel `kernel.bin` and the `user.img` initramfs
   module.
2. The kernel initialises IDT, memory/paging, drivers, filesystems, networking
   and the scheduler.
3. The `user.img` module (the `KUA1` format) is extracted into RAMFS `/tmp`;
   every userland ELF is executed from there.
4. The kernel creates system tasks (`systemd`, `idle`, `dhcpd`, `netpoll`, …)
   and userland services bring up `sshd`, `httpd`, `ksshd` and others.
5. The console shows a login screen (`root` and `demo`).

The install image (`make release`) additionally carries an MBR, GRUB and an
ext2 boot partition; the MOS partition of MBR type `0x7F` is formatted on the
first boot. A disk without an MBR still works in the legacy raw mode.

## 2. Memory and W^X

Physical memory is mapped with large 4 MiB pages (PDE). Kernel pages are
supervisor-only; each user process gets its own page directory.

The user layout is the key design point:

- **PDE 2 — `[8 MiB, 12 MiB)`**: code and rodata, read-only;
- **PDE 3 — `[12 MiB, 16 MiB)`**: data/BSS, writable;
- the stack starts at 16 MiB; the ring-3 CS limit is 12 MiB.

Consequently data and stack are non-executable even though their pages are
writable. The ELF loader rejects RWX segments, and non-page-fault exceptions
from ring 3 terminate the task.

This gives an important constraint: **the kernel BSS must stay below 8 MiB**.
A user page directory reuses PDE 2 for code, so static kernel arrays above
8 MiB are not accessible in the context of a user task. That is why
`RAMFS_FILE_MAX` was not raised to 64 KiB (the `ramfs` BSS would grow to
4 MiB); instead miniz was split into deflate/inflate objects and the 32 KiB
limit was kept. Details are in [ANALYSIS.md](ANALYSIS.md).

## 3. Processes, tasks and system calls

The scheduler operates on tasks. A task has a pid, state, address space, fd
table, cwd and uid/gid. `fork` copies the address space and open files,
`execve` replaces the image with an ELF, and `wait`/`waitpid`/`reap` collect
exited children. Pipes and PTYs provide pipelines and interactive sessions.

Userland talks to the kernel only through `int 0x80`; arguments are passed in
registers and results are returned as `long`. The ABI is deliberately small and
is described in [SYSCALL_API.md](SYSCALL_API.md): files, processes, sockets,
PTY, crypto, user management, `kcmd` and a few system queries. Path-taking
syscalls resolve relative paths against the task cwd; this has been fixed and
is covered by tests.

## 4. Filesystems

The VFS resolves a path and selects the filesystem:

- **MOS** — native on-disk FS at `/`: superblock, inode table (1024 inodes),
  extent-based allocation, ordered journal, fsck and a page cache (256 × 512 B
  slots). See [FS.md](FS.md).
- **RAMFS** — in-memory FS at `/tmp`: 64 nodes, files dynamically allocated
  from the 2 MiB kernel heap, at most 524288 bytes per file.
  Userland ELFs and temporary files live here.

Ownership/group/other permissions, hard links, symlinks, rename, chmod, chown,
`openat`, `getdents` and `fsync` are supported. Extents tolerate
fragmentation. `mmap` is still simplified: a load-into-memory helper rather
than a real page-fault mapping.

## 5. Storage

ATA (IDE), AHCI and NVMe drivers sit behind the disk manager. The install image
has an MBR partition of type `0x7F` for MOS; at init the kernel finds it and
applies the LBA offset. The ext2 partition exists only for GRUB
(`kernel.bin`, `user.img`, `grub.cfg`); the kernel does not mount it. A raw
disk without an MBR is used entirely for MOS.

## 6. Networking and services

The network stack is our own: Ethernet, ARP, IPv4, ICMP, UDP, TCP, DHCP, DNS
and sockets. On top of it run the HTTP server `httpd`, the SSHv2 server `sshd`
(with SFTP), `ksshd` and other services. SSH uses curve25519-sha256, an Ed25519
host key, chacha20-poly1305, password/PBKDF2 and `ssh-ed25519` public keys.

Services and user tasks are started from `/tmp/<name>.elf`; kernel console
commands remain reachable through the `sys_kcmd` fallback. Network tests and
limits are in [SSH.md](SSH.md) and [NETWORK_TESTS.md](NETWORK_TESTS.md).

## 7. Userland and tools

User programs are static freestanding ELFs linked with a small `libk` and
`crt0`. `tools/pack_user.py` packs them into `KUA1` (`user.img`), and the kernel
extracts the archive into `/tmp`. Shell lookup order: builtin → ELF in `/tmp`,
`/bin`, `/usr/bin` → kernel console command.

Current tools:

- shell with pipes, `<`, `>`, `>>`, builtins and ELF execution;
- scripting shell: `NAME=value`/`$NAME`/`${NAME}`, `$?`, quotes, comments,
  `;`, `&&`, `||`, `*`/`?` globbing, `sh script` files, and builtins `true`,
  `false`, `sleep`, `test`/`[`; child exit statuses propagate into `$?`;
- coreutils (`mkdir`, `cp`, `mv`, `stat`, `chmod`, `chown`, `head`, `tail`,
  `wc`, `sort`, `uniq`, `tee`, `base64`, `sha256sum`);
- search/links/text: `find`, `ln`, `readlink`, `cut`, `tr`, `xxd`, `seq`,
  `basename`, `dirname`;
- archives: `tar`, `gzip`, `gunzip`, `zcat`, `zip`, `unzip` (miniz);
- daemons and applications: `sshd`, `sftp-server`, `httpd`, `nano`, `ftop`,
  `ksshd`.

The 32 KiB ELF limit is not accidental: it follows from RAMFS/BSS. That is why
utilities are small separate binaries and heavy code (miniz) is linked as
separate compressor/decompressor objects. The shell is compiled with `-Os` so
the scripting layer fits. Next: Lua 5.4 for CGI/applications (an interpreter,
no JIT).

### Console, UTF-8 and Cyrillic

The local console renders UTF-8. The terminal decodes bytes into Unicode
codepoints and stores a **font glyph index** in each cell. The font is Terminus
16 (8×16, 256 glyphs: Latin, Cyrillic, punctuation and some symbols). The
framebuffer draws all 16 glyph rows; in VGA text mode the same font is loaded
into plane 2 by `vga_load_font()`. The serial mirror still receives the raw
UTF-8 bytes; the screen shows the proper letters. The generated font and its
SIL OFL 1.1 license live in `kernel/drivers/video/font8x16.h` and
`FONT_LICENSE.txt`; the generator is `tools/gen_console_font.py`.

**Alt+Shift** switches the US/RU (ЙЦУКЕН) keyboard layout; letters and
punctuation are emitted as UTF-8. `KEY_*` codes moved from `0x80..0x9B` to
`0xE0..0xF5`, so UTF-8 continuation bytes (`0x80..0xBF`) no longer collide with
arrows/Home/Delete. `autotest keyboard` checks the toggle and input of «ф»
(`D1 84`). Local line editing is still byte-oriented (Backspace deletes a byte,
not a glyph), so use SSH for comfortable Russian editing; SSH clients send
UTF-8 as usual.

The help language is selected by `/etc/locale` (`en` or `ru`; the `lang
[en|ru]` utility writes it). With no file, kernel `help` and the user-shell
help header **default to Russian**; `lang en` enables English. The file is read
per request; command names, flags and the API are not translated. Help capture
now uses an 8 KiB buffer (the old 2 KiB `SYS_KCMD` buffer cut off the end of
the help). Other kernel/utility messages are still English — the next
localisation step.

## 8. Security

- Ring 3 is isolated by page permissions; user CS and W^X separate code and
  data.
- Filesystem permissions enforce uid/gid; root (uid 0) bypasses checks.
- Passwords are stored as salted PBKDF2 hashes; legacy FNV hashes migrate.
- Ed25519 SSH keys and `authorized_keys` management live in userland.
- No dynamic linker and no JIT reduce attack surface, but there are no modern
  mitigations such as ASLR (ELF addresses are fixed).

This is a hobby/educational OS: it is not a hardened multi-user system and has
not been independently audited.

## 9. Build, tests and release

`Makefile` builds the kernel, userland, ISO, install image and release
artifacts. Checks:

- `tests/ci-smoke.sh` — QEMU + serial: shell, `autotest vga/fs`, uid bounds,
  passwords;
- `tests/ssh-smoke.sh` — real SSH client: auth, SFTP/SCP, HTTP, shell, ftop,
  coreutils, archives, concurrent sessions, reboot;
- `tests/install-smoke.sh` — boot the installed disk without an ISO;
- `make release` — `dist/knitos-<version>-x86.{iso,img}` and checksums.

Version 0.13.0: HTTPS — `httpd` also serves TLS 1.3 on :8443 with
ChaCha20-Poly1305, X25519 and a self-signed Ed25519 certificate (see
`docs/HTTPS.md`).
Version 0.12.0: application layer — `pkg` local repository/package manager
with SHA-256 verification, `config` KEY=VALUE editor and userland `systemctl`.
Version 0.11.0: embedded Lua 5.4.8 (`lua.elf`, CGI under httpd), dynamic
RAMFS (512 KiB file limit, 2 MiB kernel heap), `SYS_TIME`, and a small
freestanding libc/math shim. `lua.elf` is ~175 KiB; the 32 KiB user ELF
limit remains for the shell/utilities but is no longer a global RAMFS limit.
Version 0.10.0: Shell 2.0 — `if/elif/else/fi`, `for`, `while`, functions
with `return`, positional parameters (`$0..`), `$#`, `export`/`env`/`unset`,
`$(...)` and `$((...))`, `source`/`.`, path globbing, and real `envp`
propagation across `exec`. The userland `sshkey` became an external utility
to keep `sh.elf` inside the 32 KiB limit.
Version 0.9.0: per-task `LANG` (inherited by fork/exec), shared EN/RU utility
message catalog and UTF-8-aware line editing in the shell and local console.
Version 0.8.1: TCP retransmit/window fixes, clean SSH session teardown and
stale-TCP-pointer detachment; the full SSH suite stays green.
Version 0.8.0: scripting shell, Alt+Shift US/RU keyboard layout, per-session
`LANG` in the shell, Russian help by default and the full 8 KiB help capture.
Version 0.7.0: Cyrillic in the local console (Terminus 8×16, UTF-8 decoder,
framebuffer and VGA plane 2), `/etc/locale` + `lang` language selection.
Version 0.6.0 delivered the documentation foundation and the utilities
`find`/`ln`/`readlink`/`cut`/`tr`/`xxd`/`seq`/`basename`/`dirname`. Next:
Shell 2.0 (control flow, functions, environment), then Lua 5.4 integration.

## 10. Where to look next

- [SYSCALL_API.md](SYSCALL_API.md) — ABI;
- [KERNEL_API.md](KERNEL_API.md) — internal kernel API;
- [FS.md](FS.md) — MOS/VFS;
- [DRIVER_MANAGER.md](DRIVER_MANAGER.md) — drivers;
- [SSH.md](SSH.md) — SSH and SFTP;
- [NETWORK_TESTS.md](NETWORK_TESTS.md) — network checks;
- [ANALYSIS.md](ANALYSIS.md) — decision history and diagnostics;
- [LANGUAGE_POLICY.md](LANGUAGE_POLICY.md), [GLOSSARY.md](GLOSSARY.md) —
  language policy and terms.
