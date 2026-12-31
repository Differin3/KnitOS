# KnitOS glossary

One vocabulary for the Russian and English documents. The canonical term is
on the left; the explanation is in English.

| Term | Meaning in KnitOS |
|------|-------------------|
| **ring 0 / ring 3** | x86 privilege levels. The kernel and console shell run in ring 0; user processes run in ring 3. Ring 3 cannot access kernel memory due to page permissions. |
| **syscall** | System call via `int 0x80`. The ABI and numbers are in [SYSCALL_API.md](SYSCALL_API.md). |
| **task** | Scheduler task (process or kernel thread). It has a pid, state, address space, fd table, cwd and uid/gid. |
| **fork / exec / wait** | The process model: `fork` clones a task, `execve` replaces it with an ELF, `wait`/`waitpid`/`reap` collect exited children. |
| **fd / ofile** | A file descriptor in the task table (`TASK_FD_*`) and an open file in the VFS (`open_file`). Kinds: file, pipe, PTY, socket. |
| **pipe** | A unidirectional channel between tasks; the basis of `|` pipelines. |
| **PTY** | Pseudo-terminal (master/slave). Interactive sessions, `nano`, `ftop` and SSH shells use it. |
| **initramfs / KUA1** | The GRUB `user.img` module with a `KUA1` archive. The kernel extracts it into `/tmp`, where userland ELFs are executed from. |
| **GRUB / Multiboot2** | Bootloader and protocol that hand control and modules (`kernel.bin`, `user.img`) to the kernel. |
| **ELF** | Executable format. KnitOS userland binaries are static, freestanding, with no dynamic linker. |
| **W^X** | Write XOR Execute: code/rodata are read-only, data/stack are writable but non-executable. In userland this is achieved with the PDE 2/3 layout and a 12 MiB user CS limit; JIT is impossible. |
| **PDE / CR3** | Page-directory entry (4 MiB page) and the register holding the current task's directory. User directories map code in PDE 2 and data/stack in PDE 3. |
| **PAE / NX** | x86 extensions for >4 GiB and hardware NX. Not implemented yet; W^X uses segment limits and PDE permissions. |
| **kernel BSS** | Static kernel data (`ramfs`, heap, buffers). It must stay below 8 MiB because PDE 2 is used for user code. This is why a RAMFS file is limited to 32 KiB. |
| **RAMFS** | In-memory filesystem mounted at `/tmp`: 64 nodes, dynamic file data, max 524288 bytes per file; holds userland ELFs and temporary files. |
| **MOS** | KnitOS' native on-disk filesystem (`/`). Inode table, extents, ordered journal, fsck, page cache; up to 1024 inodes, names up to 255 bytes. |
| **VFS** | Virtual filesystem layer: resolves paths against cwd, selects MOS/RAMFS, implements mount, open, stat, rename, link and symlink. |
| **journal / fsck** | MOS journal and recovery/consistency check at mount time. |
| **page cache** | Sector cache for MOS; `fs_sync()` flushes dirty slots. |
| **MBR 0x7F / ext2 boot** | In the install image: an MBR partition of type `0x7F` is MOS; an ext2 partition carries GRUB, the kernel and `user.img`. |
| **systemd** | KnitOS service manager/task; in shell output it may mean the system service. |
| **libk / crt0** | Minimal userland library (printf, malloc, strings, crypto) and ELF startup code that calls `main`. |
| **pack_user.py** | Builds `user.img` (`KUA1`) from ELF files and enforces the name/size limits. |
| **miniz** | Vendored raw DEFLATE/INFLATE and CRC-32 core for `gzip`, `zip`, `unzip`; the build links only the needed half to stay under 32 KiB. |
| **gzip / ustar / ZIP / DEFLATE** | Formats understood by our archivers. The gzip wrapper and ZIP container are userland code; DEFLATE comes from miniz. |
| **PATH / builtin** | Shell command lookup in `/tmp`, `/bin`, `/usr/bin`; order: `builtin → userland ELF → kernel command`. |
| **LANG / locale** | Selection of the language for user messages and help. The system choice is `/etc/locale` (`en`/`ru`, written by `lang [en|ru]`); with no file help defaults to Russian. `LANG=en|ru` in the shell overrides message/help language for that session. Commands, flags and the ABI are not translated; see [LANGUAGE_POLICY.md](LANGUAGE_POLICY.md). |
| **scripting shell** | POSIX-like subset in `sh.elf`: `NAME=value`, `$NAME`/`${NAME}`, `$?`, quotes, comments, `;`, `&&`, `||`, `|`, redirections, `*`/`?` globbing and `sh script` files; builtins `true`, `false`, `sleep`, `test`/`[`. No loops/if/functions yet. |
| **ЙЦУКЕН / Alt+Shift** | Russian keyboard layout for the local console. Alt+Shift toggles US/RU; letters are emitted as UTF-8. `KEY_*` codes moved to 0xE0..0xF5 so they do not collide with UTF-8 continuation bytes. |
| **Terminus / bitmap font** | 8×16 bitmap font (256 glyphs) used by the console for Latin, Cyrillic and punctuation. Terminal cells store a glyph index; VGA loads the font into plane 2, the framebuffer draws its rows. OFL 1.1 license in `kernel/drivers/video/FONT_LICENSE.txt`. |
| **UTF-8** | String/output encoding. The terminal decodes bytes into Unicode codepoints before rendering; SSH clients send UTF-8. Local keyboard input is still byte/ASCII-only. |
| **CI / test matrix** | Automated checks: QEMU `ci-smoke` (128/512 MiB), `ssh-smoke`, `install-smoke`, `make release`. |
| **install image** | Bootable disk `dist/knitos-<version>-x86.img`: MBR + GRUB + ext2 boot + MOS partition. |
| **Lua** | Planned embeddable language for CGI and application logic; an interpreter, no JIT because of W^X. |
