# Changelog

## 0.13.0 — HTTPS/TLS 1.3 для httpd (2026-12-31)

- В `httpd` встроен минимальный **TLS 1.3**-сервер (RFC 8446) на 8443:
  `TLS_CHACHA20_POLY1305_SHA256`, X25519, Ed25519-сертификат
  (`CN=knitos.local`, самоподписанный), HKDF-SHA256, шифрование записей,
  проверка клиентского Finished. Реализация — `user/tls.c`, `user/tls.h`,
  сертификат — `user/tls_cert.h`.
- `httpd` слушает одновременно 8080 (HTTP) и 8443 (HTTPS) через `accept` с
  коротким таймаутом; обычные и CGI-ответы идут через общий транспорт
  (`http_conn`) и работают по TLS.
- Новый `SYS_TIME`/крипто-примитивы уже были в ядре; TLS использует
  `SYS_CRYPTO` (X25519, Ed25519, HMAC-SHA256, ChaCha20-Poly1305).
- Тесты: `ssh-smoke` получил проброс порта 18443→8443 и проверки
  «HTTPS serves index over TLS 1.3» и «HTTPS runs Lua CGI»; добавлена ранняя
  проверка стартовой страницы `default /www/index.html is the KnitOS site`.
- Стартовая страница `/www/index.html` переделана в полноценный лендинг
  KnitOS (тёмная тема, возможности, терминал, SSH/CGI-примеры, устройство ОС):
  `user/www_index.html` + генератор `tools/gen-www-index.py` →
  `user/www_index.h`, встроенный в `httpd`.
- Надёжность больших HTTP/HTTPS-ответов: очередь ретрансмиссии TCP поднята
  с 5 до 16 сегментов (BSS ~7.15 МиБ < 8 МиБ), `send_all`/TLS `send_n`
  повторяют отправку при переполнении окна; исправлены зависимости сборки
  объектов от `tcp_connection.h`.
- Документация: `docs/HTTPS.md`, обновлены `APP_LAYER.md`/README/архитектура.
- Исправлены две ошибки в ходе реализации: порядок early/master secrets
  (`HKDF-Extract(0,0)` требует 32 нулевых байта IKM) и 64-битный счётчик
  nonce в `make_nonce` (сдвиг 32-битного `unsigned long` на 32+ давал
  лишний XOR).
- Проверено: полный `ssh-smoke` (включая HTTPS), `ci-smoke`, `install-smoke`,
  `check-docs`, `make release`; артефакты — в `docs/ANALYSIS.md`.

## 0.12.0 — прикладной слой: пакеты, конфигурация, сервисы (2026-12-31)

- `pkg` — локальный пакетный менеджер: репозиторий `/pkg/repo/index`
  (`name version sha256 description`), пакеты `/pkg/repo/NAME.pkg`,
  установка в `/usr/bin/NAME.elf`, база `/pkg/installed`.
  Команды `list`, `installed`, `info`, `install`, `remove`, `update`, `verify`;
  install/verify проверяют SHA-256 содержимого через kernel crypto.
- `config` — редактор `KEY=VALUE`-конфигураций в `/etc`
  (`get`, `set`, `unset`, `list`), сохраняет комментарии и порядок строк.
- `systemctl` — пользовательская обёртка над менеджером сервисов ядра
  (`list/start/stop/restart/enable/disable`), удобна из скриптов и SSH.
- `user/pkg.elf`, `user/config.elf`, `user/systemctl.elf` включены в initramfs;
  документация — `docs/APP_LAYER.md`.
- Тесты: новый блок `ssh-smoke` «package manager, config, services» —
  локальный пакет `hello2` (verify/install/run/info/remove), `config set/get/
  unset/list`, `systemctl list`.
- Проверено: `ssh-smoke` (полный), `ci-smoke`, `install-smoke`, `check-docs`,
  `make release`; артефакты — в `docs/ANALYSIS.md`.

## 0.11.0 — Lua 5.4 и CGI (2026-12-31)

- Встроен **Lua 5.4.8** (vendored `third_party/lua-5.4.8`): ядро языка,
  base/table/string/math/utf8/coroutine/io/os/debug. Сборка — freestanding
  32-бит без JIT; `user/lua.elf` (~175 КиБ) собран с `-Os`, `--gc-sections`.
- Мини-libc для Lua: `stdio` с форматами `%f/%e/%g`, файлы/потоки поверх
  syscall, `stdlib` (`strtod`, `qsort`, `getenv`), `string`, `ctype`,
  `setjmp/longjmp`, матфункции (x87), `time/localtime/strftime/locale`.
  64-битные деления добавлены своими `__divdi3`-хелперами (без libgcc).
- Новый syscall `SYS_TIME (64)` — Unix-время из RTC для `os.time`.
- RAMFS стал динамическим: файлы выделяются из ядра (куча 2 МиБ), лимит файла
  поднят с 32 КиБ до **512 КиБ**; `pack_user.py` и `task_exec_user_argv_env`
  согласованы. Это позволило загрузить `lua.elf` (~175 КиБ).
- `httpd` выполняет CGI-скрипты `*.lua` из `/www`: дочерний `/tmp/lua.elf`
  получает CGI/1.1-окружение (`QUERY_STRING`, `REQUEST_METHOD`, `SCRIPT_NAME`,
  `SCRIPT_FILENAME`, `SERVER_*`, `REMOTE_ADDR`), stdout захватывается через
  pipe и становится HTTP-ответом; stderr уходит в `/dev/null`.
- Тесты: новый блок `ssh-smoke` «Lua 5.4 + CGI» проверяет `lua -v`, арифметику/
  строки/таблицы и CGI `hello.lua?x=1` (QUERY_STRING, Content-Type).
- Проверено: `ci-smoke`, `ssh-smoke` (полный), `install-smoke`, `check-docs`,
  `make release`; артефакты — в `docs/ANALYSIS.md`.

## 0.10.0 — Shell 2.0 (2026-12-31)

- Управляющие конструкции: `if/elif/else/fi`, `for ... in ...; do ...; done`,
  `while ...; do ...; done`; вложенные блоки и многострочные скрипты.
- Функции `name() { ...; }`, `return N`, позиционные параметры `$0..$9`,
  `${N}`, `$#`, `$@`/`$*`, `shift`; аргументы скрипта и `sh -c '...' name args`.
- `export NAME=value`, `unset`, `env`, `set`; экспортированные переменные
  передаются дочерним процессам через настоящий `envp` (новый путь
  `task_exec_user_argv_env`, `crt0` передаёт `envp` третьим аргументом main).
- `$(...)` запускает команду в дочернем shell и подставляет вывод; `$((...))`
  вычисляет целочисленную арифметику (`+ - * / %`, скобки, переменные).
- `source`/`.` выполняет файл в текущем shell (с аргументами для `$1..`);
  globbing поддерживает пути с каталогом (`dir/*.txt`, `/etc/*.conf`).
- `test`/`[` получил числовые сравнения `-eq -ne -lt -le -gt -ge`.
- Лимит строки аргумента `SYS_EXECVE` поднят с 127 до 1023 байт, чтобы
  длинные команды SSH (`sh -c`) не обрезались.
- `sshkey` вынесен из shell в отдельную утилиту `user/sshkey.elf`;
  `sh.elf` собран с `-Oz` и остаётся меньше 32 КиБ.
- Тесты: новый блок `ssh-smoke` «Shell 2.0» проверяет конструкции, функции,
  `export`/`env` (включая дочерний `sh -c`), `$(...)`, `source`, globbing и
  аргументы `$0/$1/$2/$#`; `ci-smoke` — регрессии загрузки/UTF-8.
- Проверено: `ci-smoke`, `ssh-smoke` (полный прогон), `install-smoke`,
  `check-docs`, `make release`; артефакты — в `docs/ANALYSIS.md`.

## 0.9.0 — русский runtime для утилит и UTF-8-редактирование (2026-12-31)

- Язык стал свойством задачи ядра (`task.lang_ru`): наследуется через
  `fork`/`exec`; новые `SYS_GETLANG (62)` и `SYS_SETLANG (63)`. Shell перед
  каждым внешним сегментом выставляет язык из `LANG=` или `/etc/locale`, поэтому
  утилиты видят тот же язык, что shell и help.
- Общий каталог сообщений `user/lib/catalog.h`: таблица EN/RU для usage и
  ошибок внешних утилит; `printf`/`snprintf` переводят шаблон формата (данные
  пользователя не переводятся). Shell и sshd линкуются с `stdio_noi18n`, чтобы
  остаться в пределах 32 КиБ.
- UTF-8-редактирование строки: в shell и локальной консоли Backspace/Delete
  удаляют целый кодпоинт, стрелки/Home/End двигаются по кодпоинтам, перерисовка
  считает колонки по символам. Serial-консоль принимает 2-байтные UTF-8 байты
  (кириллица).
- Тесты: `ci-smoke` проверяет кириллицу в Backspace/Delete локальной строки;
  `ssh-smoke` — `LANG=ru|en` в usage утилит и UTF-8-редактирование в
  интерактивном shell.
- Проверено: `ci-smoke`, `install-smoke`, `ssh-smoke` (полный прогон),
  `check-docs`, `make release`; артефакты — в `docs/ANALYSIS.md`.

## 0.8.1 — устойчивость SSH и TCP (2026-12-31)

- TCP: начальное окно `cwnd` равно MSS, а не 1 байту; сегменты больше не
  отправляются сверх очереди ретрансмиссии; при исчерпании ретрансмиссий
  клиенту отправляется RST; FIN из `CLOSE_WAIT` и ACK для `LAST_ACK`
  обрабатываются корректно; повторный SYN при потерянном SYN-ACK получает
  повторный SYN-ACK.
- Сессия SSH: shell-потомки больше не наследуют транспортный сокет;
  relay завершается сразу после команды, не удерживая слот `MaxSessions`;
  при закрытии TCP-соединения сокеты отцепляются от его слота, чтобы
  отложенное закрытие старого сокета не завершало новую сессию.
- Тест `ssh-smoke` принимает `SSH_TEST_RETRIES` (по умолчанию 3); полный
  прогон без повторов всё ещё изредка ловит таймаут под QEMU TCG.
- Проверено: `ssh-smoke --skip-build` (все проверки), `check-docs`,
  `install-smoke`, `ci-smoke`; артефакты — в `docs/ANALYSIS.md`.

## 0.8.0 — скриптовый shell, русская клавиатура и язык по умолчанию (2026-12-31)

- Скриптовый shell: переменные `NAME=value`, `$NAME`/`${NAME}`, `$?`,
  комментарии `#`, кавычки `'...'`/`"..."` и `\`, операторы `;`, `&&`, `||`,
  конвейер `|`, перенаправления `<`/`>`/`>>`, glob `*`/`?` в текущем
  каталоге, запуск файлов `sh script` (с пропуском UTF-8 BOM) и `sh -c`.
- Новые builtins: `true`, `false`, `sleep`, `test`/`[` ( `-e`, `-f`, `-d`,
  `-z`, `-n`, `=`, `!=`, `!` ). Код возврата дочерних задач ядра
  (`SYS_EXIT` → `SYS_WAIT`) теперь попадает в `$?`.
- Локальная клавиатура: Alt+Shift переключает US/RU (ЙЦУКЕН); буквы и знаки
  вводятся как UTF-8. Коды `KEY_*` перенесены из 0x80..0x9B в 0xE0..0xF5,
  чтобы continuation bytes UTF-8 не путались со стрелками/Home/Delete;
  `autotest keyboard` проверяет переключение и ввод «ф» (`D1 84`).
- `LANG=en|ru` в shell переопределяет язык сообщений и help в сессии; для
  ядра shell передаёт `help en|ru`. `lang [en|ru]` и `/etc/locale` остаются
  системной настройкой; без файла help по умолчанию русский, `lang` без
  аргументов показывает `ru (default)`.
- `help` больше не обрезается: буфер `SYS_KCMD` — 8 КиБ, буфер help shell —
  8 КиБ; serial-зеркало пропускает UTF-8.
- Тесты: `ci-smoke` запускает `autotest keyboard`; `ssh-smoke` проверяет
  скриптовые возможности, glob, статусы, `LANG` и переключение языка;
  `shell-smoke`/`ci-smoke` корректно декодируют UTF-8 в serial. В `ssh-smoke`
  команда повторяется после клиентского таймаута: под QEMU TCG сессия
  изредка зависает (известная нестабильность окружения).
- Пока не сделано: русские сообщения/usage большинства внешних утилит
  (сделан shell и новые builtins), полноценное UTF-8-редактирование строки
  в локальной консоли, Lua.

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
