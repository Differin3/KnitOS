# Changelog

## 0.7.0 — кириллица в консоли и русский help (2026-12-23)

- Локальная консоль выводит UTF-8: терминал декодирует кодпоинты, хранит в
  ячейке индекс глифа и рисует шрифт Terminus 16 (8×16, 256 глифов: латиница,
  кириллица, пунктуация) на framebuffer; в VGA text mode шрифт загружается в
  plane 2. Файл `kernel/drivers/video/font8x16.h` сгенерирован
  `tools/gen_console_font.py`, лицензия OFL 1.1 — в `FONT_LICENSE.txt`.
- `autotest vga` проверяет декодирование «П» (UTF-8 `D0 9F`) в индекс глифа.
- Runtime-язык: `/etc/locale` (`en`/`ru`), утилита `lang [en|ru]`. `help`
  ядра и help пользовательской оболочки переключаются на русский без
  перезагрузки; имена команд, флаги и API остаются английскими.
- Обновлены `docs/ARCHITECTURE.*`, `docs/LANGUAGE_POLICY.*`, `docs/GLOSSARY.*`,
  README и `tests/ssh-smoke.sh` (проверка `lang ru` → русский help → `lang en`).
- Пока не сделано: русские сообщения об ошибках/usage утилит, ввод с русской
  раскладки клавиатуры (нужен отдельный протокол событий), скриптовый shell.

## 0.6.0 — русский как язык объяснения; новые инструменты (2026-12-23)

- Зафиксирована языковая политика: английский — машинный контракт (команды,
  флаги, синтаксис, syscall/API, пути), русский и английский — равноправные
  языки объяснения системы. Добавлены `docs/LANGUAGE_POLICY.{md,ru.md}` и
  `docs/GLOSSARY.{md,ru.md}`.
- Написано полное архитектурное руководство на двух языках:
  `docs/ARCHITECTURE.ru.md` / `docs/ARCHITECTURE.md` (загрузка, память и W^X,
  процессы, syscall, ФС, сеть, userland, безопасность, тесты, ограничения).
  Добавлен русский перевод `docs/FS.ru.md`.
- `tools/check-docs.py` проверяет обязательные пары документов и учитывает
  legacy-документы; цель Makefile `docs-check`, шаг CI `Check documentation
  parity`.
- Новые утилиты: `find`, `ln` (hard/symlink), `readlink`, `cut`, `tr`, `xxd`,
  `seq`, `basename`, `dirname`. Для них добавлены системные вызовы
  `SYS_SYMLINK (60)` и `SYS_READLINK (61)` и обёртки в `user/syscall.h`.
- `tests/ssh-smoke.sh` проверяет новые утилиты, жёсткие/символические ссылки
  и `readlink`; README/справочник команд обновлены.
- Runtime-локализация help/ошибок по `LANG` и кириллица в консоли пока не
  входят в этот релиз — это следующий этап после документационного
  фундамента.

## 0.5.0 — архивы и сжатие (2026-12-23)

- Портировано минимальное ядро **miniz** (raw DEFLATE/INFLATE + CRC-32;
  `MINIZ_NO_STDIO`, `MINIZ_NO_TIME`, `MINIZ_NO_ARCHIVE_APIS`,
  `TDEFL_LESS_MEMORY=1`; локальные shim-заголовки для libk). Исходники и
  лицензия лежат в `user/lib/miniz/`.
- Добавлены `tar` (ustar create/list/extract, `-C`, архивы через pipeline),
  `gzip` (компрессор), `gunzip`/`zcat` (декомпрессор с проверкой CRC/ISIZE),
  `zip`/`unzip` (deflate, data descriptors, рекурсия каталогов, `-l`/`-d`).
- Лимит RAMFS-файла остался 32 КиБ: miniz-код разделён на deflate/inflate
  объекты, каждый бинарник линкует только нужную половину, `-Os` +
  `--gc-sections`; размеры ELF 5.6–22.5 КиБ.
- Исправлена работа с относительными путями: `SYS_STAT` теперь идёт через
  `vfs_stat`; `chmod`/`chown`/`link`/`rename`/`symlink` разрешают путь
  относительно cwd задачи (это нужно и shell, и `tar -C`, и `zip`).
- `tests/ssh-smoke.sh` проверяет tar/gzip/zip-раундтрип, относительные пути,
  pipeline `tar|gzip`/`gunzip|tar`, а также чтение созданных архивов
  host-инструментами (Python `tarfile`/`gzip`/`zipfile`).
- Ограничения: `tar` пропускает symlink/PAX; `gunzip` читает один gzip-член;
  `unzip` не поддерживает шифрование/ZIP64; `zip` не добавляет файлы в
  существующий архив (создаёт заново).

## 0.4.0 — userland coreutils и shell-перенаправления (2026-12-23)

- Добавлены 14 нативных userland-утилит: `mkdir`, `cp`, `mv`, `stat`,
  `chmod`, `chown`, `head`, `tail`, `wc`, `sort`, `uniq`, `tee`, `base64`,
  `sha256sum`. Они собираются как отдельные freestanding ELF и пакуются в
  initramfs (`boot/user.img`).
- В user shell: разбор операторов `|`, `<`, `>`, `>>` (в том числе для
  команд конвейера), поиск программ в `/tmp`, `/bin`, `/usr/bin` (`name.elf`
  или `name`), приоритет `builtin → userland ELF → kernel console command`;
  поэтому userland-утилиты работают в конвейерах и с перенаправлениями.
- Общие помощники вынесены в `user/lib/util.h`; в `user/syscall.h` добавлены
  обёртки `sys_chown` и `sys_link`.
- `tests/ssh-smoke.sh` проверяет coreutils, `chown`, `sha256sum` против
  эталонного хеша, `base64`, конвейеры и input/output-перенаправления.
- Ограничения первой версии: `cp` не рекурсивный; `tail`, `sort`, `uniq`,
  `base64` читают вход до 200 КиБ; кавычки, `2>`, `&` и `;` пока не
  поддерживаются shell. `head` и `sha256sum` работают потоково.

## 0.3.0 — установка на диск (2026-12-23)

- Добавлен загрузочный установочный образ диска (`make install-disk` /
  `make release`): MBR + GRUB, ext2 boot-раздел с `/boot/kernel.bin`,
  `/boot/user.img` и `/boot/grub/grub.cfg`, отдельный раздел MOS-ФС типа
  `0x7F`. Образ грузится BIOS/GRUB напрямую, без ISO.
- Ядро ищет MBR-раздел `0x7F` при `fs_init` и работает с MOS-ФС через
  смещение раздела; raw-диски (старая схема) и все существующие тесты
  работают как раньше (`disk_partition_reset()` в `disk_select`).
- `tools/mk-install-disk.sh` собирает образ без loop/mount: `grub-mkimage`,
  `mke2fs -d`, Python-сборка MBR. Первый запуск форматирует MOS-раздел.
- `tests/install-smoke.sh` проверяет загрузку установленного образа без ISO,
  запись файла в MOS-раздел и его сохранность после перезагрузки.
- CI: установка `e2fsprogs`, сборка образа в `make release`, запуск
  `install-smoke`; артефакт `dist/` включает `.img`.

## 0.2.9 — ftop: корректные данные и обновление (2026-12-23)

- `ftop` теперь обновляется по таймеру, а не ждёт нажатия клавиши: добавлен
  неблокирующий `SYS_READ_NB` / `pty_slave_read_nb`; для консоли остаётся
  неблокирующее чтение клавиатуры/serial.
- Первый кадр показывает загрузку CPU за реальный секундный интервал, а не
  среднее с момента загрузки; убраны «вечные» 40% systemd на первом экране.
- Бар памяти честно подписан `heap`; добавлен `ram total` из размера RAM,
  принятого ядром. Дробная часть MiB теперь считается правильно
  (`64.0M` вместо `64.2M`, `128.0M` вместо `128.5M`).
- `sysinfo_s.ram_total_bytes` добавлен в kernel/user ABI (end-of-struct,
  совместимо по смещениям старых полей).
- `ssh-smoke` проверяет два живых кадра `ftop 2`, подписи heap/ram и
  форматирование 64 МиБ как `64.0M`.

## 0.2.8 — P0 «Надёжность и вес» (2026-12-23)

- **Initramfs userland.** 14 user ELF-программ упаковываются `tools/pack_user.py`
  в `iso/boot/user.img`; GRUB передаёт его как Multiboot2-модуль (`module2`),
  ядро распаковывает файлы в `/tmp`. Сервисы, `runelf`, `ptyrun` и
  `autotest user` запускают ELF из файлов. Образ ядра уменьшился примерно на
  200 КБ; запас до границы 8 МиБ вырос примерно до 288 КБ.
- **Блокировки ФС.** Глобальная рекурсивная блокировка `FsGuard` сериализует
  MOS-ФС, ramfs, VFS и таблицу ofile. `ssh-smoke` проверяет 4 параллельные
  SFTP-сессии (32 файла), переживающие перезагрузку.
- **W^X userland.** Код/rodata — read-only PDE, данные/стек — отдельный
  writable PDE; user CS ограничен 12 МиБ, поэтому исполнение данных/стека
  даёт #GP. Загрузчик ELF отклоняет RWX-сегменты и проверяет границы.
  Исправлен баг exec, сбрасывавший PDE данных у forked-задач.
- **Целостность файлов.** `ramfs_write` больше не усекает файлы >32768 молча;
  `pack_user.py` проверяет лимит при сборке. ELF линкуются с
  `-z max-page-size=0x100`, чтобы `sshd.elf` помещался в RAMFS.
- **Релиз-инженерия.** Версия 0.2.8, `make release` (ISO/ядро/user.img +
  SHA256SUMS), CI-прогоны `ci-smoke` на 128 и 512 МБ, `ssh-smoke` на 256 МБ.
- **Тесты.** `ci-smoke` — PASS; `ssh-smoke` — PASS (включая 8 быстрых
  последовательных SSH-сессий, nano, SFTP/SCP, 32-файловый стресс).
