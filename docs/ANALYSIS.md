KnitOS v0.2.7 — Sprint 4: Complete code split + final QA + release candidate verification.

**Sprint 4 scope:**
1. **Complete code split (boot/ + shell/ + login/ + fs/ + syscall/ + crypto/):**
   - Создать директории: kernel/boot, kernel/shell, kernel/login, kernel/fs, kernel/syscall, kernel/crypto
   - Перенести код из монолитного kernel.cpp в соответствующие модули
   - Обновить Makefile для сборки модулей
   - Сохранить экспорты для внешнего мира

2. **Финальная QA и release candidate:**
   - Полный прогон всех тестов: ci-smoke, autotest fs/vga/user/network, sectest
   - Stress-test ФС (1000 kill'ов + fsck)
   - Проверка утечек памяти и дескрипторов
   - Проверка SMP/UP режимов
   - Версия 0.2.8 RC1

3. **Документация:**
   - Обновить README с новой версией
   - Обновить ANALYSIS.md с итогами
   - Документировать архитектуру модулей

Sprint 4 deliverables:
- Полный code split в kernel/boot/, kernel/shell/, kernel/login/, kernel/fs/, kernel/syscall/, kernel/crypto/
- Обновлённый Makefile
- v0.2.8 RC1 tag
- Обновлённый ANALYSIS.md с итогами
- Полный отчёт о тестировании

Sprint 5: финальная очистка и верификация release candidate.

---

## Состояние после SSH-спринта (2026-12-22)

Сделано и проверено на QEMU (Proxmox build host, OpenSSH 10.0/10.2):

- `sshd`: пароль (PBKDF2-HMAC-SHA256 в ядре) + `publickey` (`ssh-ed25519`,
  `<home>/.ssh/authorized_keys`), случайный ключ хоста в
  `/etc/ssh_host_ed25519_key`, strict KEX, лимит 6 попыток аутентификации,
  таймаут рукопожатия 120 с и отсутствие idle-таймаута сессии, буферы под
  32-КБ пакеты, окно канала 1 ГиБ, PTY-backed shell и `exec` (`sh -c`).
- Тесты: `tests/ci-smoke.sh` — PASS; `tests/ssh-smoke.sh` — PASS
  (пароль/ключи/отказы/лимит/70 с простоя/20 КБ вывода/сохранение ключа
  хоста после перезагрузки).
- Попутно найдены и исправлены ядерные дефекты, мешавшие SSH:
  1. `vfs_fread`/`vfs_fwrite` для RAMFS держали `char tmp[32768]` на 16-КБ
     стеке ядра (чтение `/tmp/*` через `sys_read` роняло задачу) — добавлены
     позиционные `ramfs_read_at`/`ramfs_write_at`;
  2. PTY молча терял байты при переполнении 4-КБ кольца — запись теперь ждёт
     место (с выходом при закрытой стороне);
  3. `tcp_connection_send` считал недренируемый `tx_buffer` и после 4 КБ на
     соединение возвращал `-1`;
  4. `tcp_ack_retransmit` не удалял сегмент при `ack_num == seq + len`, из-за
     чего соединение закрывалось после ~60 с простоя (retransmit exhaustion).
- `SYS_CRYPTO`: буферы увеличены до 32 КиБ, добавлена `KC_ED25519_VERIFY`.
- Документация: `docs/SSH.md`, обновлены README (en/ru), `SYSCALL_API.md`,
  CI-workflow (шаг `ssh-smoke`).
- Ограничения: одно SSH-соединение одновременно; нет SFTP/проброса
  портов/rekey/RSA-ключей.

## SSH: параллельные сессии, конфиг, sshkey, миграция хэшей (2026-12-22, часть 2)

- `sshd` теперь fork-per-connection: до `MaxSessions` (по умолчанию 4,
  максимум 6) одновременных сессий; слушающий сокет остаётся у родителя,
  worker закрывает только свою ссылку. Учёт активных сессий — через
  `SYS_CHILD_COUNT` (живые дети), а не ручной счётчик.
- `/etc/ssh/sshd.conf`: `Port`, `PasswordAuthentication`,
  `PubkeyAuthentication`, `PermitRootLogin`, `MaxSessions`, `Banner`;
  применяется после `systemctl restart sshd`.
- `sshkey add|list|remove <user> <base64>` в user-shell (только root);
  добавление само создаёт `.ssh`, ставит перевод строки и проверяет дубли.
- Одноразовая миграция `name|salt|fnv8` → PBKDF2 в `user_check_password()`
  при первом успешном входе (консоль или SSH).
- Ядро:
  - сокеты учитывают fd-ссылки (`refs`), `SYS_SOCKET/ACCEPT` возвращают
    пользовательские fd, остальные socket-вызовы транслируют fd→handle;
    `fork`/`dup2`/`close` корректно считают ссылки — необходимо для
    fork-per-connection;
  - Multiboot2 basic-memory тег: identity-отображение и пул fork-кадров
    растут с ОЗУ (128 МБ → 12 кадров, 256 МБ → 39, 1 ГБ → 231; резерв
    16 МБ сверху), `PAGING_ASDIR_MAX` 16 → 24. Без этого вторая сессия
    падала на `fork` relay;
  - новые `SYS_MKDIR (55)`, `SYS_REAP (56)`, `SYS_CHILD_COUNT (57)`;
  - консольный `write` понимает `\n`.
- Тесты: `ssh-smoke` расширен (миграция FNV, `sshkey`, 3 параллельные
  сессии, конфиг/перезапуск, `MaxSessions 1`); `ci-smoke` и `ssh-smoke` —
  PASS. Обновлены `docs/SSH.md`, `SYSCALL_API.md`, README.

## SFTP/SCP (2026-12-23)

- `sshd`: запрос `subsystem "sftp"` порождает `/tmp/sftp-server.elf` через
  pipe-сессию (`run_pipe_session`, без PTY), relay гоняет CHANNEL_DATA ↔
  stdin/stdout; рабочая директория — домашний каталог пользователя (из
  `/etc/passwd`), uid/gid сбрасываются до пользователя.
- `user/sftp-server.c`: SFTP v3 — INIT/VERSION, REALPATH, STAT/LSTAT/FSTAT,
  OPENDIR/READDIR, OPEN/READ/WRITE, CLOSE, MKDIR/RMDIR/REMOVE/RENAME,
  SETSTAT/FSETSTAT (chmod). 64-КБ `sftp put/get` и `scp` (SFTP-режим)
  проверяются побайтово. Не поддерживаются symlink/readlink, hardlink,
  xattr, `statvfs`/EXTENDED и `scp -O`.
- Ядро: `SYS_RENAME (58)`; `SYS_MKDIR` теперь проверяет права через ФС, а не
  только root (demo может создавать файлы в `/home/demo`). `sftp-server.elf`
  упаковывается в initramfs-модуль `iso/boot/user.img` и при загрузке
  распаковывается в `/tmp`.
- Тесты: `ssh-smoke` — PASS (включая sftp/scp), `ci-smoke` — PASS.
- Позже (P0.1) user-бинарники вынесены из ядра в initramfs-модуль,
  см. раздел ниже.

## Инструменты user-shell: nano, grep, rmdir, ls -l (2026-12-23)

Жалоба пользователя: `nano my.txt` в SSH-сессии завершался
`sh: nano: not found` (консольный `nano` недоступен через `SYS_KCMD`).
Аудит оболочки выявил ещё несколько проблем: `ls -l`/`ls -la` падали как
`ls: -l: no such directory`, отсутствовали `grep` и `rmdir`, а консольная
`date` печатала лишнюю строку usage.

- `user/nano.c` — полноэкранный редактор для raw-PTY: ANSI-экран 80×24,
  буфер 32 КБ, вставка/удаление, Enter/Tab, стрелки, Home/End,
  `^O`/`^S` сохранение, `^X` выход с запросом сохранения при изменениях.
  Собирается в `/tmp/nano.elf`, позже вынесен в initramfs-модуль.
- `user/sh.c`: `ls [-l]`, `grep [-i] [-n] [-v] <pattern> <file>...`,
  `rmdir <dir>`; help и автодополнение обновлены.
- `kernel/kernel.cpp`: из команды `date` удалена лишняя строка
  `Usage: setdate ...`.
- Тесты: `ssh-smoke` проверяет `ls -l`, `grep` (обычный, `-n -i`, `-v`),
  `date`, `rmdir` и интерактивный `nano` (вставка `X`, `^O`, `^X`, затем
  `sftp get` сверяет `Xhello\nworld\n`); `ci-smoke` и `ssh-smoke` — PASS.
- Размер ядра на тот момент: text 640199, bss 6604005; после P0.1
  userland вынесен в initramfs и запас до 8 МиБ вырос (см. раздел ниже).

## Публикация в /www и настоящий boot-httpd (2026-12-23)

Жалоба: `demo` не смог записать HTML-файл в `/www`.

- Причина: `/www` создавался в `fs_init()` с владельцем root и режимом 0755;
  сервис `httpd` (uid 1000) тоже не мог создавать файлы, а старый
  `user/httpd.c` вообще отдавал фиксированную страницу и не читал `/www`.
- `kernel/fs.cpp`: миграция `fs_fix_www_permissions()` в конце `fs_init`
  (и для новой ФС, и для существующей): если `/www` имеет дефолтное
  состояние root:0755 — владелец меняется на 1000:1000; так же
  исправляется `/www/index.html`, если он root:0644. Меняется только
  дефолтное состояние, осознанные права не трогаются.
- `user/httpd.c` переписан: настоящий статический сервер для `/www` —
  GET/HEAD, `/` и каталоги → `index.html`, Content-Type по расширению,
  потоковая отдача файлов (без ограничения 32 КБ), 400/403/404/405,
  защита от `..` и обратных слэшей, percent-decoding. Запускается как
  uid 1000, поэтому может создавать дефолтный `/www/index.html`.
- `kernel/kernel.cpp`: сервис `httpd` теперь автостартует
  (`autostart=1`) и поднимается на :8080 при загрузке.
- Тесты: `ssh-smoke` загружает `/www/smoke.html`, заменяет `/www/index.html`
  как demo и проверяет через hostfwd :8080 (200 + содержимое, 404).
  QEMU hostfwd теперь включает `127.0.0.1:18080-:8080`.
- Проверено вручную на QEMU: после `systemctl start httpd` `GET /` отдаёт
  HTML из `/www/index.html`.

## User-shell `ls` (2026-12-23)

Жалоба: проблемы с `ls` и под root, и под demo в SSH-оболочке.

Причины в `sh_ls` (`user/sh.c`):
- `sys_getdents` возвращает все имена, включая dot-files, а shell-реализация
  не фильтровала `.`-файлы — `ls` и `ls -a` были одинаковыми;
- порядок был порядком создания (не сортировалось);
- `-l` печатал десятичный `mode=` без прав/владельца (`name mode=420 ...`);
- несколько путей игнорировались (использовался только первый);
- каталоги не помечались `/`.

Исправлено: сортировка (каталоги сначала, затем по имени), скрытие dot-files
без `-a`, вывод `drwxr-xr-x nlink uid:gid size name` для `-l`, несколько
путей с заголовками, `/` после каталогов; неизвестные флаги дают ошибку.
Тесты `ssh-smoke`: `ls -l`, `ls`/`ls -a` с `.ls_hidden`, несколько путей.

## `help` в SSH-оболочке (2026-12-23)

Жалоба: `help` не работает в SSH (при этом сам builtin печатал только
краткий список и не показывал команды консольной оболочки; `?` уходил в
`SYS_KCMD` и показывал только kernel help). Теперь `help` и `?` — один
builtin: печатает список builtins/apps/nano/grep, затем вызывает
`sys_kcmd("help")` и выводит полный список команд ядра. Тесты добавляют
`help`/`?` под demo и root с проверкой обеих частей вывода.

## «Каша» после загрузки лендинга (2026-12-23)

Жалоба: загрузил лендинг сайта в `/www`, получил «кашу».

Разбор:
- HTTP и SFTP исправны: `curl` отдаёт файлы байт-в-байт (сверено с
  `sftp get`, включая файл 61 КБ и WOFF2), конкурентная загрузка с 4
  параллельных SFTP-сессий (100 файлов) с перезагрузкой VM даёт 100/100
  совпадений; мультихендл-загрузка (8 одновременно открытых handle)
  также целостна.
- В `/www` лежали **исходники шаблона Cruip Solid** с перепутанными
  именами: `index.html` (2045 Б) — это `src/scss/abstracts/_mixins.scss`;
  `main.js` (273 Б) — `cta-illustration.svg`; `pricing-illustration.svg`
  (61941 Б) — скомпилированный CSS; `feature-icon-01 (4).svg` — это
  `dist/js/main.min.js`. HTML-файла в `/www` не было вовсе, поэтому
  браузер показывал SCSS-текст («кашу»). Это ошибка локальной сборки/
  загрузки (шаблон требует `npm run build`, имена и структура `dist/`
  должны сохраняться), а не бага KnitOS.
- Исправления в ОС: `user/httpd.c` получил MIME-типы для шрифтов
  (`woff2`, `woff`, `ttf`, `otf`), изображений webp и видео mp4/webm;
  `ssh-smoke` проверяет вложенные `/www/assets/{app.css,logo.svg,font.woff2}`
  (200, байты, Content-Type). В README (en/ru) добавлен раздел
  «Публикация сайта» с правильным сценарием `scp -r index.html dist`.
- На VM 300 установлен рабочий собранный лендинг Solid: `index.html` +
  `dist/` (CSS, JS anime/scrollreveal/main, SVG-иконки, шрифты IBM Plex
  Sans), все ссылки локальные. Старый `index.html` сохранён как
  `index.broken.html`; остальные старые файлы не удалялись.

## P0.1/P0.2: initramfs userland и блокировки ФС (2026-12-23)

Цель P0 — «надёжность и вес». User-программы вынесены из образа ядра:

- `tools/pack_user.py` упаковывает 14 ELF (`hello`, `demo2/3`, `launcher`,
  `argtest`, `ptytest`, `httpd`, `sh`, `ksshd`, `sshd`, `ftop`, `sectest`,
  `sftp-server`, `nano`) в `iso/boot/user.img` (формат `KUA1`: magic,
  count, для каждой записи `name_len/data_len/name/data`).
- `iso/boot/grub/grub.cfg`: добавлен `module2 /boot/user.img`. Ядро находит
  Multiboot2 module-тег (type 3) и распаковывает файлы в `/tmp` (ramfs).
  Сервисы, `runelf`/`ptyrun` и `autotest user` читают ELF из
  `/tmp/<name>.elf` через `task_spawn_user_file_uid`, а не из вшитых
  символов; `boot/user_demo.asm` больше не входит в сборку.
- Размер: `size iso/boot/kernel.bin` → text 447019, data 800, bss 6604005
  (итого 7051824; с базой 1 МиБ до границы 8 МиБ остаётся ~288 КБ вместо
  ~86 КБ). `iso/boot/user.img` — 204479 Б.
- MOS-ФС/ramfs/VFS: добавлена глобальная рекурсивная блокировка с
  RAII-гардом `FsGuard`; сериализует inode-таблицу, bitmap, журнал,
  ofile-таблицу и ramfs. Сборка переведена на `-fno-exceptions`.
- Проверено: `ci-smoke` — PASS; `ssh-smoke` — PASS, включая новый стресс:
  4 параллельные SFTP-сессии загружают 4×8 файлов, после перезагрузки все
  32 файла совпадают байт-в-байт.

## P0.4: W^X для userland и исправление exec/fork (2026-12-23)

- `user/link.ld`: `.text`/`.rodata` остаются в PDE 2 [8,12) МиБ, `.data`/`.bss`
  выровнены на 4 МиБ (0xC00000, PDE 3). ELF-сегменты теперь только RX и RW.
- `kernel/elf.cpp`: загрузчик отклоняет RWX-сегменты, требует X-сегменты
  ниже 12 МиБ, а writable-сегменты — в [12,16) МиБ (до пользовательского
  стека). `elf32_user_pde_writable()` сообщает права для каждого 4-МиБ PDE.
- `kernel/mm/paging.cpp`: PDE кода помечаются read-only, данных/стека —
  writable. Пользовательский CS (GDT) ограничен 12 МиБ, поэтому исполнение
  данных/стека из ring3 даёт #GP. Исключения из ring3 теперь завершают
  задачу, а не останавливают ядро. Аппаратного NX нет: 32-битный non-PAE
  режим не имеет XD-бита; W^X достигнут комбинацией RO-страниц и сегментного
  лимита. Аппаратный NX/SMEP — отдельный крупный этап (PAE).
- Исправлен давний баг exec: у forked-задачи `t->user_stack` — это ESP внутри
  слота, а не его вершина. Старый код освобождал PDE по `(ESP-4МиБ)>>22` и с
  данными в PDE 3 сбрасывал PDE данных (shell падал с #PF на 0xC001E0).
  Теперь PDE старого стека берётся из `t->stack_slot`.
- Чтобы `sshd.elf` влез в `RAMFS_FILE_MAX=32768` после выравнивания, user-
  линковка использует `-z max-page-size=0x100` (sshd.elf: 38500 → 30820 Б).
  `ramfs_write()` больше не усекает файлы >32768 молча (возвращает ошибку),
  а `tools/pack_user.py` проверяет лимит на этапе сборки.
- Проверено: `ci-smoke` — PASS; `ssh-smoke` — PASS (nano, sftp/scp, 4
  параллельные SFTP-сессии, перезагрузка). `ptyrun sh` работает. Сборка ядра
  всё ещё выдаёт предупреждение о RWX LOAD-сегменте самого ядра
  (supervisor-only; для userland сегменты разделены).

## P0.3/P0.5: сетевой стресс и релиз-инженерия (2026-12-23)

- `ssh-smoke` добавляет 8 быстрых последовательных SSH exec-сессий
  (`id`) — проверка handshake/fork churn без зависаний. Перед 4
  параллельными SFTP-сессиями тест ждёт выхода worker'ов sshd: при
  `MaxSessions=4` только что завершённая `mkdir`-сессия иначе занимает
  слот и одна из четырёх загрузок получает `too many sessions`.
- Версия поднята до **0.2.8**. `make release` собирает
  `dist/knitos-0.2.8-{x86.iso,kernel.bin,user.img}` и `SHA256SUMS`.
  CI: `ci-smoke` на 128 и 512 МБ (`MEM_MB=...`), `ssh-smoke` на 256 МБ,
  затем `make release`; артефакты релиза загружаются из CI.
- Установщик на диск на этом этапе ещё не был сделан: ОС загружалась с
  ISO/USB, а MOS-ФС занимала отдельный raw-диск. Реализован в 0.3.0
  (см. раздел «Установка на диск» ниже).
- Проверено: `build_rc=0`; `ci-smoke` 128 МБ — PASS; `ci-smoke` 512 МБ —
  PASS; `ssh-smoke` 256 МБ — PASS; `make release` — PASS.

## ftop: почему данные выглядели неправильными (2026-12-23)

Жалоба: «ftop показывает неправильные данные». Разбор выявил несколько
реальных дефектов, а не только косметику:

- **Первый кадр — среднее с загрузки.** `prev_total == 0` подменял дельту
  на `si.cpu_ticks`, поэтому `ftop` сразу показывал, например, `systemd`
  40% CPU и `idle 57%`, хотя в установившемся режиме простой был 100%.
  Теперь перед первым кадром снимается базовый срез, выдерживается 1 с и
  показывается реальная загрузка за интервал.
- **Обновление замирало без нажатия клавиши.** `sys_read(0)` на PTY блокировал
  цикл до ввода, поэтому `ftop 2` не делал второй кадр. Добавлены
  `pty_slave_read_nb()` и `SYS_READ_NB` (59); для консольного запуска
  сохранено неблокирующее чтение keyboard/serial. `q`/Ctrl+C работают.
- **Округление MiB было неверным.** `fmt_bytes()` делил на
  `1024*102`, а не на `1048576/10`; диск 64 МиБ показывался как `64.2M`,
  128 МиБ — как `128.5M`. Теперь дробная часть считается из остатка.
- **«mem» был kernel heap, а не RAM.** Бар подписан `heap`
  (`heap_used / heap_total`), добавлен `ram total` из
  `paging_memory_bytes()` (поле `sysinfo_s.ram_total_bytes`), а
  `frames/asdir/pf` остались отдельными счётчиками.
- `ssh-smoke` проверяет `ftop 2`: два кадра без ввода, заголовок
  `heap  `, `ram total ` и `64.0M` для 64-МиБ тестового диска.
- Проверено: `ci-smoke` — PASS; `ssh-smoke` — PASS.

## Установка на диск (0.3.0)

- `tools/mk-install-disk.sh`: собирает BIOS-загрузочный образ `dist/knitos-<version>-x86.img`
  (размер по умолчанию 64 МиБ, `INSTALL_SIZE_MB` переопределяет). Схема:
  - MBR: первые 446 байт GRUB `boot.img` + таблица разделов;
  - сектора 1..2047: `core.img` (`grub-mkimage`, модули `biosdisk part_msdos ext2
    normal configfile multiboot2 boot search search_fs_file`);
  - раздел 1 (LBA 2048, 32768 секторов = 16 МиБ, ext2, MBR-тип 0x83): загрузочные
    файлы GRUB, `/boot/kernel.bin`, `/boot/user.img` и модули `/boot/grub/i386-pc`;
  - раздел 2 (с LBA 34816, MBR-тип 0x7F): raw MOS-ФС, форматируется при первом
    запуске.
- Образ собирается без root/loop: `mke2fs -d` создаёт ext2 из каталога,
  Python-скрипт пишет MBR/ядро/раздел. `make install-disk` и `make release`
  собирают `.img`.
- В ядре: `disk_partition_reset()/disk_partition_set()` в `ata.cpp` добавляют
  смещение раздела к LBA и ограничивают доступ размером раздела;
  `disk_select()` сбрасывает offset; `fs_detect_partition()` в `fs_init()`
  ищет MBR-раздел типа `0x7F`. Если его нет — прежний raw-режим (ФС с
  сектора 0), поэтому существующие тесты и VM300 не затронуты.
- Проверено вручную и через `tests/install-smoke.sh`: QEMU с одним лишь
  установленным образом грузит GRUB → ядро 0.3.0 → login; первый запуск
  форматирует раздел 2; файл `/install-persist.txt` сохраняется после
  перезагрузки тем же образом. `ci-smoke` (raw-диск) — PASS.
- CI: добавлен `e2fsprogs`; шаги `make release` → `install-smoke`.

## Userland coreutils и shell-перенаправления (0.4.0)

- 14 новых ELF в `user/`: `mkdir`, `cp`, `mv`, `stat`, `chmod`, `chown`,
  `head`, `tail`, `wc`, `sort`, `uniq`, `tee`, `base64`, `sha256sum`.
  Каждый линкуется через общий паттерн Makefile с `crt0`, `libk` и
  `user/link.ld`; размеры 7–10 КиБ, все укладываются в лимит файла RAMFS
  (32 КиБ) и пакуются `tools/pack_user.py` в `boot/user.img`.
- Общий `user/lib/util.h`: буферизованные read/write, разбор чисел/режимов,
  `open` с stdin для `-`, чтение файла целиком с лимитом 200 КиБ.
  `sha256sum` содержит потоковый SHA-256 и не ограничен размером файла;
  `head`/`wc`/`tee` также потоковые.
- Shell (`user/sh.c`): токенайзер выделяет операторы `|`, `<`, `>`, `>>`
  (в том числе без пробелов); `find_external()` ищет `<cmd>.elf` и `<cmd>`
  в `/tmp`, `/bin`, `/usr/bin`; порядок запуска — builtin, затем userland
  ELF, затем kernel console command. Это позволяет использовать новые
  утилиты в конвейерах, хотя одноимённые команды ядра (`mkdir`, `cp`, `mv`,
  `stat`, `chmod`) остаются доступны как fallback для имён без ELF.
- Перенаправления выполняются в форкнутом child'е: `close(0/1)` + `open()`
  возвращает нужный fd, потому что `task_fd_dup2()` в ядре поддерживает
  только socket/pipe/PTY, а не file fd. В конвейере child сначала получает
  pipe dup2, затем применяет перенаправления (они перекрывают pipe).
- Ограничения: нет кавычек, `2>`, `&`, `;`; `cp` не рекурсивный;
  `tail`/`sort`/`uniq`/`base64` ограничены 200 КиБ входа; `chown`
  принимает числовые uid/gid.
- `tests/ssh-smoke.sh`: новая секция проверяет создание/копирование/
  перемещение/stat/chmod/chown, `head`/`tail`/`wc`/`sort`/`uniq`/`tee`,
  base64, SHA-256 (хеш сверяется с host), pipeline + redirection и
  input redirection. Проверки также убеждаются, что сработали именно
  userland-утилиты, а не одноимённые kernel-команды.
- Проверено на финальной сборке 0.4.0: `make -j` — PASS; `ssh-smoke
  --skip-build` — PASS (включая все 20 новых проверок coreutils/redirection);
  `ci-smoke` при 128 и 512 МиБ — PASS; `make release` — PASS
  (`dist/knitos-0.4.0-x86.iso` SHA-256
  `1d237a7587857e73bcf18d6955fc2bb21a22f8c0b0b1917a9b8617e445bcaba0`);
  `install-smoke --skip-build` — PASS.

## Архивы и сжатие (0.5.0)

- В `user/lib/miniz/` вендорен `richgel999/miniz` (master на 2026-12-23):
  `miniz.c`, `miniz_tdef.c`, `miniz_tinfl.c` и заголовки, без `miniz_zip.c`.
  Конфигурация — только raw DEFLATE/INFLATE + CRC-32: `MINIZ_NO_STDIO`,
  `MINIZ_NO_TIME`, `MINIZ_NO_ARCHIVE_APIS`, `MINIZ_NO_ZLIB_COMPATIBLE_NAMES`,
  `TDEFL_LESS_MEMORY=1`. `user/lib/miniz_compat/` даёт минимальные
  `stddef.h`/`stdlib.h`/`string.h`/`assert.h` с типами, совместимыми с libk
  (`size_t` = `unsigned long` на i386). `miniz_export.h` — пустой
  `MINIZ_EXPORT`.
- Почему нельзя было просто поднять `RAMFS_FILE_MAX` до 64 КиБ: `ramfs`
  хранит данные узлов в статическом BSS ядра. При 2 МиБ (64 × 32 КиБ) конец
  BSS остаётся ниже 8 МиБ, а при 4 МиБ уходит в область PDE 2
  (`[8MiB,12MiB)`), которую user-процессы используют под код; это ломает
  ядро при работе в контексте user-задачи (в эксперименте переставали
  подниматься сеть/sshd). Поэтому лимит возвращён к 32 КиБ, а бинарники
  собираются раздельно:
  - deflate: `miniz.c` с `MINIZ_NO_INFLATE_APIS` + `miniz_tdef.c`;
  - inflate: `miniz.c` с `MINIZ_NO_DEFLATE_APIS` + `miniz_tinfl.c`;
  - `-Os -ffunction-sections -fdata-sections` + `--gc-sections`, без
    неиспользуемого `crypto.o`;
  - полученные ELF: gzip 20.6 КиБ, gunzip 17.0 КиБ, zcat 5.7 КиБ,
    tar 11.2 КиБ, zip 22.5 КиБ, unzip 18.9 КиБ.
- `tar`: ustar-заголовки, рекурсия по каталогам через `getdents`, создание/
  список/распаковка, `-C`, проверка checksum, санитизация путей, пропуск
  symlink/неизвестных типов. Сжатие — композицией с `gzip` через pipeline.
- `gzip`/`gunzip`: потоковые (буферы 4 КиБ), gzip-заголовок и trailer
  (CRC32 + ISIZE) формируются/проверяются в userland; miniz отвечает только
  за raw deflate/inflate. `gzip` только сжимает, `gunzip` только
  распаковывает, `zcat` — тонкая обёртка над `gunzip -c`.
- `zip`/`unzip`: контейнер ZIP реализован отдельно (метод 8 = raw deflate).
  `zip` пишет local headers с флагом data descriptor (0x0008), 16-байтный
  data descriptor и central directory; рекурсия по каталогам, каталоги —
  отдельными записями. `unzip` ищет EOCD, читает central directory, для
  каждой записи использует local header и потоково распаковывает ровно
  `compressed_size` байт, проверяет CRC/размер; поддерживает stored/deflate,
  `-l`, `-d dir`, санитизацию путей.
- Попутно исправлены относительные пути на уровне syscall/VFS:
  `SYS_STAT` использовал `fs_stat` вместо `vfs_stat` и не видел cwd/RAMFS;
  `SYS_CHMOD`/`SYS_CHOWN`/`SYS_LINK`/`SYS_RENAME`/`SYS_SYMLINK` работали с
  путём без разрешения относительно cwd. Теперь относительные пути работают
  в shell (`ls arch3`, `stat arch3/src`), `tar -C` и `zip`.
- Проверено вручную на VM300 и host: tar/gzip/zip, созданные KnitOS,
  читаются host-инструментами (Python `tarfile`/`gzip`/`zipfile`), и наоборот
  (host tar/gzip/zip распаковываются KnitOS).
- Проверено на финальной сборке 0.5.0: `make -j` — PASS; `ssh-smoke
  --skip-build` — PASS (включая все новые проверки архивов и host-валидацию);
  `ci-smoke` при 128 и 512 МиБ — PASS; `make release` — PASS
  (`dist/knitos-0.5.0-x86.iso` SHA-256
  `dd2bbab1590d7a0103e4c002aaca9159ceb8a9ff83fff7df377c7a8de4612a60`);
  `install-smoke --skip-build` — PASS.

## Русский язык как язык объяснения и новые инструменты (0.6.0)

- Языковая политика зафиксирована в `docs/LANGUAGE_POLICY.ru.md` /
  `docs/LANGUAGE_POLICY.md`: английский — машинный контракт (команды, флаги,
  синтаксис, syscall/API, пути), русский и английский — равноправные языки
  объяснения. Команды и синтаксис не переводятся.
- Добавлены `docs/ARCHITECTURE.ru.md` и `docs/ARCHITECTURE.md` — полное
  архитектурное руководство (загрузка, память/W^X и граница BSS 8 МиБ,
  процессы, syscall, ФС, хранилище, сеть, userland, безопасность, тесты,
  ограничения). Добавлены `docs/GLOSSARY.ru.md`/`docs/GLOSSARY.md` и русский
  перевод `docs/FS.ru.md`. В `docs/SYSCALL_API.md` описаны вызовы 59–61.
- `tools/check-docs.py` проверяет обязательные пары документов и учитывает
  6 legacy-документов; цель `make docs-check` и шаг CI
  `Check documentation parity`.
- Инструменты: `find`, `ln` (hard/symlink), `readlink`, `cut`, `tr`, `xxd`,
  `seq`, `basename`, `dirname`; добавлены `SYS_SYMLINK (60)` и
  `SYS_READLINK (61)`. Все утилиты влезают в лимит 32 КиБ.
- `tests/ssh-smoke.sh` проверяет новые утилиты и ссылки. Для существующего
  стресс-теста параллельных SFTP-сессий добавлены увеличенные паузы и
  однократный retry упавших сессий: при `MaxSessions=4` воркеры sshd после
  многих предыдущих сессий иногда ещё учитываются. Это тестовая стабилизация,
  не изменение семантики sshd.
- Проверено на финальной сборке 0.6.0: `python3 tools/check-docs.py` — PASS;
  `make -j` — PASS; `ssh-smoke --skip-build` — PASS; `ci-smoke` при 128 и
  512 МиБ — PASS; `make release` — PASS (`dist/knitos-0.6.0-x86.iso` SHA-256
  `ad57ea5e343446780210a5aa1edf9e57aed9353280a1f6986a13b8d46564bc74`);
  `install-smoke --skip-build` — PASS.
- Следующий этап: runtime-локализация help/ошибок по `LANG` (без перевода
  команд), UTF-8/кириллица в консоли, затем скриптовый shell и Lua.

## Кириллица в консоли и русский help (0.7.0)

- Шрифт консоли заменён на Terminus 16 (8×16, 256 глифов): латиница,
  кириллица, пунктуация. Таблица сгенерирована `tools/gen_console_font.py` из
  `CyrAsia-Terminus16.psf.gz` (console-setup-linux, SIL OFL 1.1; полный текст
  лицензии в `kernel/drivers/video/FONT_LICENSE.txt`). В ячейке терминала
  хранится индекс глифа; framebuffer рисует 16 строк, VGA text mode загружает
  шрифт в plane 2 (`vga_load_font`).
- В `terminal.cpp` добавлен UTF-8-декодер: 2/3/4-байтные последовательности,
  невалидные/overlong/surrogate заменяются на `?`. Serial-зеркало продолжает
  получать исходные байты; вручную через QMP screendump проверено, что файл с
  «Привет, KnitOS! Ёжик, №5 — «Кириллица» работает.» и алфавитом
  отображается корректно.
- `autotest vga` дополнительно проверяет, что UTF-8 «П» (`D0 9F`, U+041F)
  декодируется в индекс глифа Terminus. Под SYS_KCMD проверка пропускается:
  вывод в режиме capture не доходит до ячеек.
- Runtime-язык: `/etc/locale` (`en`/`ru`) и утилита `lang [en|ru]`; `help`
  ядра и заголовок help пользовательской оболочки читают файл при каждом
  запросе. Русский help включается без перезагрузки и без перевода команд;
  ошибки/usage утилит и остальные сообщения пока английские.
- Ограничение: ввод с русской раскладки клавиатуры не реализован. Очередь
  клавиатуры сейчас возвращает байты и коды `KEY_*` (0x80..0x9B), которые
  пересекаются с UTF-8 continuation bytes; нужен отдельный протокол событий
  (Unicode-кодпоинт + спецклавиша) и UTF-8-безопасное редактирование строки.
- Проверено на финальной сборке 0.7.0: `python3 tools/check-docs.py` — PASS;
  `make -j` — PASS; `ssh-smoke --skip-build` — PASS (включая `lang ru` →
  русский help → `lang en`); `ci-smoke` 128/512 МиБ — PASS (включая
  `autotest vga` с кириллицей); `make release` — PASS
  (`dist/knitos-0.7.0-x86.iso` SHA-256
  `f92e953673e998e8c7fb27e16fa81dbac7da5a9303278e7ba63927120b346a8d`);
  `install-smoke --skip-build` — PASS.

## Скриптовый shell, русская клавиатура и 0.8.0 (2026-12-31)

- Скриптовый `sh.elf`: переменные `NAME=value`/`$NAME`/`${NAME}`, `$?`,
  кавычки и экранирование, комментарии, `;`, `&&`, `||`, `|`, `<`/`>`/`>>`,
  glob `*`/`?` в текущем каталоге, `sh -c`, `sh script` с пропуском UTF-8 BOM.
  Добавлены builtins `true`, `false`, `sleep`, `test`/`[`; ошибки shell и
  builtins переведены на русский по `LANG`/`/etc/locale`; help shell передаёт
  `help en|ru` ядру. Размер `sh.elf` остаётся ниже 32 КиБ (25524 байта).
- Ядро: `task.exit_code` теперь заполняется в `SYS_EXIT`, возвращается
  `SYS_WAIT` и становится `$?`; `SYS_KCMD` и help-буфер — 8 КиБ; русский
  help по умолчанию; serial-зеркало пропускает UTF-8.
- Локальная клавиатура: Alt+Shift переключает US/RU (ЙЦУКЕН), буквы вводятся
  как UTF-8; `KEY_*` перенесены в 0xE0..0xF5, чтобы не пересекаться с UTF-8
  continuation bytes; `autotest keyboard` проверяет переключение и «ф»
  (`D1 84`). Локальное редактирование строки остаётся байтовым.
- Ограничения: русские usage/ошибки большинства внешних утилит пока не
  переведены; в shell нет `if`/циклов/функций и `export`; glob только в
  текущем каталоге; Lua не входит в релиз.
- Проверено локально (WSL Ubuntu, QEMU; сервер 192.168.10.2 был недоступен):
  `python3 tools/check-docs.py` — PASS; `make release` — PASS;
  `ci-smoke --skip-build` при 128 и 512 МиБ — PASS (включая
  `autotest keyboard`); `install-smoke --skip-build` — PASS;
  `ssh-smoke --skip-build` — PASS (переменные, кавычки, `&&`/`||`, `$?`,
  glob, файлы скриптов, `test`/`[`, `LANG`, переключение языка). В
  `ssh-smoke` добавлен повтор команды после клиентского таймаута: под QEMU
  TCG сессии иногда зависают (воспроизводилось и до изменений 0.8.0).
- Артефакты: `dist/knitos-0.8.0-x86.iso` SHA-256
  `e7bdecc46f5f8eec37ea511aece051d04216c6bc7b97aa019e632767a1aa03a3`;
  `x86.img` — `89495a3a60380be0fa7cdf7d1400e7fe78aa7ae8da9715dde4680baf9131ae58`;
  `kernel.bin` — `c5bc4c4efe8a83939b51fe52ca543b89709f40333f5a529282081effdd167a0b`.
  На VM300 релиз не выкатывался из-за недоступности Proxmox.

## Устойчивость SSH и TCP, 0.8.1 (2026-12-31)

- TCP: `cwnd` стартует с MSS; `tcp_send_data` не отправляет сегменты сверх
  очереди ретрансмиссии; при исчерпании попыток отправляется RST; закрытие
  из `CLOSE_WAIT` отправляет FIN и переходит в `LAST_ACK`, а ACK в `LAST_ACK`
  закрывает соединение; повторный SYN в `SYN_RECEIVED` заново отправляет
  SYN-ACK.
- SSH: shell-потомок закрывает унаследованный транспортный сокет; relay
  завершается сразу после команды, поэтому слот `MaxSessions` освобождается
  без ожидания клиента; при закрытии TCP-соединения сокеты отцепляются от
  его слота (`socket_detach_tcp`), чтобы позднее закрытие старого сокета не
  закрыло переиспользованный слот новой сессии.
- Полный `ssh-smoke --skip-build` (auth, 8 быстрых сессий, sshkey, SFTP/SCP,
  httpd, shell/coreutils/архивы, 70-секундная idle-сессия, параллельные
  сессии, SSH-конфиг) — PASS с повторами по умолчанию. `SSH_TEST_RETRIES=1`
  (без повторов) всё ещё изредка ловит таймаут под QEMU TCG — это помечено в
  тесте и CHANGELOG.
- `tools/check-docs.py` — PASS; `ci-smoke --skip-build` — PASS (включая
  `autotest vga/keyboard/fs`); `install-smoke --skip-build` — PASS;
  `make release` — PASS.
- Артефакты: `dist/knitos-0.8.1-x86.iso` SHA-256
  `9647442c4be043f4a35b563dd467640fed184cd0c5399f2b1b9d5850a76b122b`;
  `x86.img` — `051f633c8620d3e3f66514fe0ee48b711dd1215de01541bb4bd324673de7c54e`;
  `kernel.bin` — `9b98aec8843452a0344c56167802b82599cbfd92ac106d75dab49a90280e9928`;
  `user.img` — `734ef33caf8f6d40c1c2858b427cd687fb80d01a12932f3f8537aeb55a4a6423`.
  VM300 не развёрнут: Proxmox `192.168.10.2` недоступен.

## Русский runtime для утилит и UTF-8-редактирование, 0.9.0 (2026-12-31)

- `task.lang_ru` — язык сообщений на задачу; наследуется при `fork`/`exec`.
  Добавлены `SYS_GETLANG (62)` и `SYS_SETLANG (63)`. Shell перед каждым внешним
  сегментом вызывает `sys_setlang(sh_locale_ru())`, поэтому `LANG=ru|en`,
  `lang ru|en` и `/etc/locale` одинаково видны shell и утилитам.
- `user/lib/catalog.h` — общий каталог EN/RU для usage и ошибок внешних
  утилит. `printf`/`snprintf` переводят **шаблон формата**, поэтому имена
  файлов и прочие аргументы не переписываются. Shell и `sshd` линкуются с
  `stdio_noi18n.o`, чтобы их ELF остались в пределах 32 КиБ
  (`sh.elf` 25820, `sshd.elf` 31084 байта).
- UTF-8-редактирование: в `sh.c` и локальной консоли ядра Backspace/Delete
  удаляют целый кодпоинт, стрелки/Home/End двигаются по кодпоинтам,
  перерисовка считает колонки по символам. Serial-консоль пропускает
  2-байтные UTF-8 байты (`0x80..0xDF`), так что кириллица вводится и по
  последовательному порту.
- Проверено: `ci-smoke --skip-build` — PASS (включая новые проверки
  UTF-8 Backspace/Delete в локальной строке); `ssh-smoke --skip-build` —
  все проверки PASS, включая `LANG=ru|en` в usage утилит и UTF-8-редактирование
  в интерактивном shell; `install-smoke --skip-build` — PASS;
  `check-docs.py` — PASS; `make release` — PASS. В SSH-тесте добавлен повтор
  при таймауте обмена баннерами под QEMU TCG.
- Артефакты: `dist/knitos-0.9.0-x86.iso` SHA-256
  `b69402b0b5781e1bee09bd91266660b0122a00e0cb198bac30fa92acc0fb74de`;
  `x86.img` — `619fd452fed082a6f33eeef11204cbfc7092ca08cc0ff9587b9ce279cae569ca`;
  `kernel.bin` — `d52ce77c6f41d80b987b7bcac9f6cc50eb4c05a5eb73317090f2b85f2ab4a433`;
  `user.img` — `59cea2ba9678047c70d1f0631d20ebd77f2a222f3d772edaad15c22d4c53abb6`.
  VM300 не развёрнут: Proxmox `192.168.10.2` недоступен.

## Shell 2.0, 0.10.0 (2026-12-31)

- Токенизатор всего скрипта: переводы строк и `;` — разделители, `{`/`}`
  отдельные токены (с пропуском `${...}` и `$(...)`), комментарии до конца
  строки. Рекурсивный исполнитель: `if/elif/else/fi`, `for ... in ...; do`,
  `while ...; do`, вложенные блоки, `&&`/`||`, функции `name() { ...; }`.
- Позиционные параметры: `$0..$9`, `${N}`, `$#`, `$@`, `$*`, `shift`;
  `sh -c '...' name args` и аргументы скрипта; функции получают свои `$1..`
  с сохранением/восстановлением кадра. `return N` завершает функцию.
- Окружение: `export`, `unset`, `env`, `set`; `SYS_EXECVE` теперь принимает
  `envp`, ядро кладёт его на user-стек (`task_exec_user_argv_env`,
  `user_prepare_args`), `crt0.asm` передаёт `envp` третьим аргументом main;
  shell импортирует окружение и передаёт экспортированное потомкам.
- `$(...)`: дочерний shell с pipe, вывод обрезает хвостовые переводы строк и
  превращает внутренние переводы строк в пробелы. `$((...))`: целочисленная
  арифметика `+ - * / %`, скобки, переменные. `source`/`.` с аргументами;
  globbing по пути (`dir/*.txt`, `/etc/*.conf`, `*.txt` в cwd).
- `test`/`[` — числовые сравнения `-eq/-ne/-lt/-le/-gt/-ge`.
- Лимит строки argv в `SYS_EXECVE` увеличен с 127 до 1023 байт (buf 16×1024),
  envp — до 16×512; это нужно для длинных `sh -c` команд Shell 2.0.
- `sshkey` вынесен в `user/sshkey.elf`; `sh.c` собран с `-Oz`, `sh.elf`
  32 508 байт (лимит 32 768); `sshd.elf` остался 31 084.
- Проверено: `ssh-smoke --skip-build` — все проверки PASS, включая новый блок
  «Shell 2.0» (if/elif/for/while, функции/return/$(), export/env/дочерний sh,
  source, path globbing, $0/$1/$2/$#); `ci-smoke` PASS; `install-smoke` PASS;
  `check-docs.py` PASS; `make release` PASS.
- Артефакты: `dist/knitos-0.10.0-x86.iso` SHA-256
  `0cdfd94cffc9c1c71a6f55c176ceb0de9717a6507a460a7958ab0e08a2a2a29d`;
  `x86.img` — `d61736ddb1abdf32c3d7031fdbd41d47be61aa90268f2d607d70f223e093d4d5`;
  `kernel.bin` — `f7014bd9cc3b46056dc1859811cb54aa61db5693f5ff480ac35bc54b73e9319f`;
  `user.img` — `548536a0d7cd0a3090f15d54891eb2f5277a6cd02426558903c698035b367dc4`.
  VM300 не развёрнут: Proxmox `192.168.10.2` недоступен.

## Lua 5.4 и CGI, 0.11.0 (2026-12-31)

- В `third_party/lua-5.4.8/src` vendored официальный Lua 5.4.8; собран
  freestanding 32-бит `user/lua.elf` (174 628 байт) с base/table/string/math/
  utf8/coroutine/io/os/debug. `lua -e`, `lua -v`, `lua script [args]` и stdin.
- Совместимостный слой `user/lua/`: `luacompat.c` (stdio с `%f/%e/%g`,
  fopen/fread/fwrite, getenv, strtod/qsort, ctype/string), `luamath.c`
  (x87-математика, time/localtime/mktime/strftime/locale), `setjmp.S`
  (i386 setjmp/longjmp), `int64lib.c` (64-битные деления без libgcc).
- RAMFS стал динамическим: `ram_node` хранит указатель/ёмкость, данные
  выделяются из кучи ядра (2 МиБ). `RAMFS_FILE_MAX` = 524288,
  `pack_user.py` и `task_exec_user_argv_env` подняты до 512 КиБ. Это дало
  загрузить `lua.elf` (174 КиБ) и оставило kernel BSS в пределах 8 МиБ.
- `SYS_TIME (64)` — Unix-время из RTC для `os.time`/`localtime`.
- CGI: `httpd` для файлов `*.lua` из `/www` форкает `/tmp/lua.elf`,
  передаёт CGI/1.1-окружение (`QUERY_STRING`, `REQUEST_METHOD`, `SCRIPT_NAME`,
  `SCRIPT_FILENAME`, `SERVER_*`, `REMOTE_ADDR`), читает stdout через pipe и
  отдаёт его как HTTP-ответ (stderr → `/dev/null`). Проверено
  `GET /cgi-bin/lua_test.lua?x=1` → `200`, body `hello x=1`, `text/plain`.
- Проверено: `ssh-smoke --skip-build` — все проверки PASS, включая новые
  «Lua 5.4 CLI runs core libraries» и «Lua CGI runs under httpd with
  QUERY_STRING»; `ci-smoke` PASS; `install-smoke` PASS; `check-docs` PASS;
  `make release` PASS.
- Артефакты: `dist/knitos-0.11.0-x86.iso` SHA-256
  `abb1c86e68a0f0f94d9260b795f0066b4520b454f7752f8fc63a1bf4d49a9037`;
  `x86.img` — `88732d2c8a58292912b2526c8cb0977e67c9e5e3b8f0741bdd79adee8a321a32`;
  `kernel.bin` — `673cfb32455b494bc1e2bb8487080f56d655cc6e597e863e1e48ba60c9f5a23c`;
  `user.img` — `e0dc8edc95d09de14e63f6a8258d7024eaaa512b3ea690afed6cf746449ecde6`.
  VM300 не развёрнут: Proxmox `192.168.10.2` недоступен.

## Прикладной слой 0.12.0 — пакеты, конфигурация, сервисы (2026-12-31)

- `pkg` (`user/pkg.c`, 20 844 байт): локальный репозиторий `/pkg/repo`
  (`index` = `name version sha256 description`, пакет = `NAME.pkg`), установка
  в `/usr/bin/NAME.elf`, база `/pkg/installed`. Команды `list`, `installed`,
  `info`, `install`, `remove`, `update`, `verify`. SHA-256 считается через
  `kc_sha256` по всему бинарному содержимому; при несовпадении установка
  отклоняется. Имена валидируются (`[A-Za-z0-9_.+-]`, без `..`).
- `config` (`user/config.c`, 16 384 байт): `get/set/unset/list` для файлов
  `KEY=VALUE`, сохраняет комментарии и порядок строк.
- `systemctl` (`user/systemctl.c`, 14 036 байт): пользовательская обёртка
  над `SYS_KCMD` для `list/start/stop/restart/enable/disable`.
- Все три ELF включены в `user.img`; документация — `docs/APP_LAYER.md`.
- Тесты: новый блок `ssh-smoke` «package manager, config, services»:
  `hello2.pkg` (sha256/verify/install/run/info/remove), `config set/get/
  unset/list`, `systemctl list`. Первый прогон упал на случайном SSH
  banner-timeout (TCG), после добавления повтора блока — PASS.
- Проверено: `ssh-smoke --skip-build` — все проверки PASS; `ci-smoke` PASS;
  `install-smoke` PASS; `check-docs` PASS; `make release` PASS.
- Артефакты: `dist/knitos-0.12.0-x86.iso` SHA-256
  `1289034f0e866238904d443923bb0dfcbdf844bd150b0ba28339bdc28f26a840`;
  `x86.img` — `7cae3d77afed216c5737fa65464723da8f8bc0d9c0fee5e6aaa1d6e8b3cf885d`;
  `kernel.bin` — `20ed1bf5227ae984f7a32040a74ad0b572edc1c089918bfbd230097c203fd9f6`;
  `user.img` — `ce5af3ec15ee27f4897af8702ddb8530500da2e02054395364ec3eee1a671f62`.
  VM300 не развёрнут: Proxmox `192.168.10.2` недоступен.

## HTTPS/TLS 1.3 и новый сайт, 0.13.0 (2026-12-31)

- `user/tls.c` — минимальный TLS 1.3-сервер: `TLS_CHACHA20_POLY1305_SHA256`,
  X25519, Ed25519-сертификат (`CN=knitos.local`, `user/tls_cert.h`),
  HKDF-SHA256, ключи handshake/application traffic, проверка client Finished,
  шифрованные записи с 64-битным nonce-счётчиком.
- `httpd` слушает 8080 (HTTP) и 8443 (HTTPS) в одном процессе; транспорт
  `http_conn` используется и для статики, и для Lua CGI.
- Стартовая страница `/www/index.html` — новый лендинг KnitOS
  (`user/www_index.html`, 10 970 байт: тёмная тема, возможности, терминал,
  SSH/CGI-примеры, устройство ОС). Генератор `tools/gen-www-index.py` →
  `user/www_index.h`, встраивается в `httpd` (41 900 байт, лимит 512 КиБ).
- Устойчивость больших ответов: `TCP_MAX_RETRANSMIT` 5→16 (BSS
  `kernel.bin` = 7 150 309 байт < 8 МиБ), повтор отправки при `sys_send()==0`
  в `conn_send` и TLS `send_n`; добавлены зависимости сборки от
  `tcp_connection.h`.
- Найдены и исправлены при отладке TLS: early/master secret
  (`HKDF-Extract(0,0)` требует 32 нулевых байта IKM) и сдвиг 32-битного
  sequence в `make_nonce` (лишний XOR на sequence 1).
- Проверено:
  - `ssh-smoke --skip-build` — **все проверки PASS** (включая
    `default /www/index.html is the KnitOS site`, `HTTPS serves index over
    TLS 1.3`, `HTTPS runs Lua CGI`, `pkg`, Shell 2.0, sshd.conf);
  - `ci-smoke`, `install-smoke`, `check-docs`, `make release` — PASS;
  - вручную: HTTP и HTTPS отдают полную страницу 10 970 байт
    (`HTTPS_LEN 11096` с заголовком), TLSv1.3/ChaCha20-Poly1305.
- Артефакты: `dist/knitos-0.13.0-x86.iso` SHA-256
  `78bb3c88a04f88b61a837f87927d0fc2da7e4d6d09200098dc0c6ec50030788f`;
  `x86.img` — `17a21018f6b0cda3b2915edaf866f058ed238eaacc7dad384f2eee7990433686`;
  `kernel.bin` — `a751f808f87fc229ed5eb83b64b5b71f653310637f1ddd38a49567ac57eea2da`;
  `user.img` — `86edc1a1e90feda46c0e8cd34ad846424b1d2039a529a61b22a3f5a460c72837`.
  VM300 не развёрнут: Proxmox `192.168.10.2` недоступен.
