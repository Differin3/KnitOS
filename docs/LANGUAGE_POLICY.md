# KnitOS language policy

KnitOS is a small OS that should be **understood**, not just booted. The
project therefore has two equal language layers.

| Layer | Language | Contents |
|-------|----------|----------|
| Machine contract | English | command names, flags, shell syntax, syscall/API/struct names, paths, protocols, log event IDs |
| System explanation | Russian **and** English | architecture, invariants, design rationale, guides, glossary, help, error/message texts |

Russian is not a command-line dialect and not a mandatory UI translation. It
is a full language for explaining the system. English remains the machine
contract language, just as in Linux where `ls`, `AUTHENTICATION` and syscall
names are not translated while documentation and messages may be localised.

## Not translated

- commands (`ls`, `cp`, `tar`, `ssh`), their flags and shell syntax;
- syscall/function/struct/field and C/C++ identifiers;
- paths (`/etc`, `/tmp`, `/www`), file names and extensions;
- standard protocol, algorithm and log-event names;
- SSH/HTTP/DNS protocol messages.

This is not a preference; it is what keeps scripts, tests, documentation and
external clients working across locales.

## Translated

- architecture documents, guides and the glossary;
- README, CHANGELOG and explanatory comments;
- user-facing help, hints and error messages (selected by `LANG`, without
  changing command names);
- future man pages and in-system help.

Russian and English versions must be **equally complete**. A situation where
the English text contains an important detail while the Russian one only has a
short summary is not acceptable. For each new document one version is written
in full first, the other is maintained at the same level, and both are checked
in CI.

## Documentation layout

- Bilingual pairs use `NAME.md` (English) and `NAME.ru.md` (Russian):
  `docs/FS.md` / `docs/FS.ru.md`,
  `docs/ARCHITECTURE.md` / `docs/ARCHITECTURE.ru.md`.
- `README.md` and `README.ru.md` are the root pair.
- New architecture and user guides must be bilingual.
- Legacy documents that currently exist in only one language are listed in
  `tools/check-docs.py` as `legacy`; they move into pairs as translations are
  added. `docs/FS.md` already has a Russian counterpart.
- Check: `python3 tools/check-docs.py` (and the CI step
  `Check documentation parity`). It fails when a required pair is missing or
  empty, or when a markdown document is not listed as a pair/legacy entry.

## Help and messages inside the system

- The canonical interface stays English; the help language is selected by
  `/etc/locale` (`en` / `ru`), written by the `lang [en|ru]` utility (root
  required). **With no file, help defaults to Russian**; `lang en` switches it
  to English. Honouring a per-session `LANG` is planned.
- Kernel `help` and the user-shell help header now switch to Russian at
  runtime, without rebooting and without translating command names. Shell
  messages and the new builtins (`cd`, `cat`, `rm`, `test`, redirection
  errors) are localised too. Russian error/usage messages of external
  utilities (coreutils/archivers) and the remaining kernel messages are the
  next step and need a message catalog.
- Cyrillic is already rendered in the local console through the terminal UTF-8
  decoder and the Terminus 8×16 font (framebuffer and VGA plane 2). Alt+Shift
  switches US/RU (ЙЦУКЕН) and letters are emitted as UTF-8; SSH clients send
  UTF-8 as usual. Local line editing is still byte-oriented (Backspace deletes
  a byte, not a glyph), so use SSH for comfortable Russian editing (see
  `docs/ARCHITECTURE.md`).
- `LANG=en|ru` in the shell overrides message/help language for the session;
  `lang` and `/etc/locale` remain the system setting. Messages from most
  external utilities are still English — the next message-catalog layer.

## Code comments

- Identifiers, APIs and file names are Latin.
- Explanatory comments and design rationale are in Russian (as in the KnitOS
  kernel); English API documents duplicate the key invariants.
- Comments are not a substitute for documentation: if a user or developer needs
  the knowledge outside the file, it must be in `docs/` in both languages.

## Definition of done

A document is "equal" when:

1. both Russian and English versions exist;
2. both describe the same invariants, limits and code paths;
3. both link to current files/sections;
4. `tools/check-docs.py` passes;
5. architecture changes update both versions in the same commit.

## Rationale

- **Compatibility.** Translating commands/APIs would break scripts, tests and
  POSIX expectations.
- **Comprehension.** The hard parts of KnitOS are its own kernel, W^X, RAMFS
  limits, MOS and ABI; those must be explained in the reader's language.
- **Fewer entities.** One contract plus two complete docs is simpler than two
  incompatible shell grammars.
- **Architecture limits.** There is no libc or dynamic linker and ELFs are
  limited to 32 KiB, so UI localisation needs catalogs/compact tables rather
  than duplicating every string in every binary.
