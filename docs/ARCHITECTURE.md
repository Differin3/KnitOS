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
- **RAMFS** — in-memory FS at `/tmp`: 64 nodes, at most 32768 bytes per file.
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
- coreutils (`mkdir`, `cp`, `mv`, `stat`, `chmod`, `chown`, `head`, `tail`,
  `wc`, `sort`, `uniq`, `tee`, `base64`, `sha256sum`);
- search/links/text: `find`, `ln`, `readlink`, `cut`, `tr`, `xxd`, `seq`,
  `basename`, `dirname`;
- archives: `tar`, `gzip`, `gunzip`, `zcat`, `zip`, `unzip` (miniz);
- daemons and applications: `sshd`, `sftp-server`, `httpd`, `nano`, `ftop`,
  `ksshd`.

The 32 KiB ELF limit is not accidental: it follows from RAMFS/BSS. That is why
utilities are small separate binaries and heavy code (miniz) is linked as
separate compressor/decompressor objects. Next: a scripting shell
(POSIX-like variables, quotes, `;`, `&&`, `||`, glob, script files) and Lua 5.4
for CGI/applications (an interpreter, no JIT).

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

Version 0.6.0: the Russian documentation foundation, new utilities (`find`,
`ln`, `readlink`, `cut`, `tr`, `xxd`, `seq`, `basename`, `dirname`) and the
`symlink`/`readlink` syscalls. Next: runtime localisation of help/errors via
`LANG`, UTF-8/Cyrillic in the console, and the scripting shell.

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
