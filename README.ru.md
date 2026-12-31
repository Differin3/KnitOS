<div align="center">

# KnitOS

**Хобби-операционная система для 32-битного x86, написанная с нуля** — загрузка через GRUB Multiboot2, собственная файловая система на диске, драйверы хранения и сети, учётные записи пользователей с правами доступа и интерактивная многосессионная оболочка.

[![CI](https://github.com/Differin3/KnitOS/actions/workflows/c-cpp.yml/badge.svg)](https://github.com/Differin3/KnitOS/actions/workflows/c-cpp.yml)
[![License: GPL-3.0](https://img.shields.io/badge/License-GPL--3.0-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/platform-i686%20(x86)-lightgrey.svg)](#требования)
[![Version](https://img.shields.io/badge/version-0.13.0-informational.svg)](#)

**[English](README.md) · Русский**

</div>

---

## Содержание

- [Обзор](#обзор)
- [Возможности](#возможности)
- [Архитектура](#архитектура)
- [Требования](#требования)
- [Сборка](#сборка)
- [Запуск в QEMU](#запуск-в-qemu)
- [Установка на диск](#установка-на-диск)
- [Первый запуск и вход](#первый-запуск-и-вход)
- [Справочник команд](#справочник-команд)
- [Публикация сайта](#публикация-сайта)
- [Тестирование и CI](#тестирование-и-ci)
- [Документация](#документация)
- [Лицензия](#лицензия)

---

## Обзор

KnitOS — монолитное ядро для **32-битного x86**, загружаемое через **GRUB Multiboot2** и работающее полностью с нуля — без libc и внешнего рантайма. Включает собственный загрузчик-обвязку, настройку IDT/прерываний, страничную адресацию, планировщик, VGA/framebuffer-консоль, стек блочных устройств (ATA / AHCI / NVMe), собственную файловую систему **MOS** с журналированием, полноценный стек **TCP/IP** и POSIX-подобную оболочку.

Поддерживает как **текстовый режим VGA**, так и **framebuffer**-консоль, работает в QEMU и может управляться через **serial-консоль** (`COM1`) — что удобно для автоматизации и тестов.

```
KnitOS 0.13.0 (dev-disk-AHCI-PCI)
```

## Возможности

<table>
<tr><td valign="top" width="50%">

**Ядро и базовая часть**
- Загрузка Multiboot2, 32-битный защищённый режим
- IDT, PIC, PIT (100 Гц), ACPI (S5 + reset), RTC
- Страничная адресация, куча, потоки ядра
- Round-robin планировщик с пользовательскими задачами (ring-3)
- Изоляция ring-3 + безопасные буферы syscall
- Собственная библиотека string/memory (без libc)

**Хранение и файловая система**
- Драйверы legacy ATA (PIO), AHCI (SATA), NVMe
- `disk_manager` — опрос и выбор контроллера
- ФС **MOS**: inode, экстенты, dirent, журнал
- Симлинки, xattr, слой VFS, fd API
- RAMFS (`/tmp`), точки монтирования

</td><td valign="top" width="50%">

**Сеть**
- Ethernet, ARP, IPv4 (со сборкой фрагментов), ICMP
- UDP, TCP (соединения + таймеры ретрансмита)
- DHCP-клиент, DNS-резолвер
- Sockets API + TCP/UDP echo-серверы
- HTTP/1.1 сервер (`/www`, Keep-Alive) и клиент; boot-сервис `httpd` (:8080) раздаёт статику из `/www`, а сам `/www` доступен для записи пользователю `demo` (через SFTP/`nano`)
- SSHv2-сервер `sshd` на `:22` — curve25519-sha256 + strict KEX, Ed25519-ключ хоста, chacha20-poly1305, пароль (PBKDF2) и открытый ключ `ssh-ed25519`, параллельные сессии (fork на соединение, `MaxSessions`), `/etc/ssh/sshd.conf`, управление ключами `sshkey`, подсистема SFTP (`sftp` / `scp` в режиме SFTP)
- `ping`, `traceroute`, `tcpdump`, `ifconfig`

**Пользователи, безопасность и оболочка**
- W^X для userland: код/rodata доступны только на чтение, данные и стек — в отдельном 4-МиБ PDE и неисполняемы благодаря лимиту user CS 12 МиБ; загрузчик ELF отклоняет RWX-сегменты
- Учётные записи (`/etc/passwd`, `/etc/shadow`, `/etc/group`)
- Хеширование паролей с солью, экран входа при загрузке
- Права в стиле POSIX (владелец/группа/прочие)
- `chmod`, `chown`, `chgrp`, `su`, `useradd`, `userdel`
- Независимые сессии оболочки
- Редактор строки: история, автодополнение Tab, перемещение курсора
- Пользовательские CLI-инструменты поверх SSH: `ls [-l] [-a] [path...]` (с сортировкой, скрытые файлы — только с `-a`), `grep [-i] [-n] [-v]`, `rmdir`, полноэкранный `nano` (`^O`/`^S` — сохранить, `^X` — выход), `sshkey`, а также нативные coreutils (`mkdir`, `cp`, `mv`, `stat`, `chmod`, `chown`, `head`, `tail`, `wc`, `sort`, `uniq`, `tee`, `base64`, `sha256sum`) и конвейеры/перенаправления shell (`|`, `<`, `>`, `>>`)
- Архивы и сжатие: `tar` (ustar create/list/extract, `-C`), `gzip`/`gunzip`/`zcat`, `zip`/`unzip`; raw DEFLATE/INFLATE взят из небольшого vendored-ядра **miniz** (маленькие утилиты по-прежнему линкуют только нужную половину — компрессор или декомпрессор)
- **Lua 5.4.8** (`lua.elf`): ядро языка + base/table/string/math/utf8/coroutine/io/os/debug; CGI-скрипты `*.lua` в `/www` обслуживает `httpd` с `QUERY_STRING` и CGI/1.1-окружением
- **HTTPS**: `httpd` также слушает **8443** с TLS 1.3 (ChaCha20-Poly1305, X25519, самоподписанный Ed25519-сертификат `CN=knitos.local`); статика и Lua CGI работают по TLS
- **Стартовая страница**: `/www/index.html` — самостоятельный лендинг KnitOS (тёмная тема, возможности, терминал, SSH/CGI и устройство ОС), отдаётся по HTTP и HTTPS
- Поиск, ссылки и текст: `find [-name] [-type]`, `ln [-s]`, `readlink`, `cut`, `tr`, `xxd`, `seq`, `basename`, `dirname`; для них добавлены системные вызовы `symlink`/`readlink`
- Русский — полноценный язык документации: политика, глоссарий и архитектурное руководство ведутся на русском и английском на равных — см. [docs/LANGUAGE_POLICY.ru.md](docs/LANGUAGE_POLICY.ru.md) и [docs/ARCHITECTURE.ru.md](docs/ARCHITECTURE.ru.md)
- Кириллица в локальной консоли: шрифт Terminus 8x16 (латиница, кириллица, пунктуация), UTF-8-декодер в терминале, отрисовка на framebuffer и загрузка шрифта в VGA plane 2. `cat` UTF-8-файла показывает русский текст. **Alt+Shift переключает раскладку US/RU** (ЙЦУКЕН, UTF-8-ввод; коды спецклавиш вынесены за диапазон UTF-8)
- Runtime-язык: `/etc/locale` (`en`/`ru`) и утилита `lang [en|ru]`; `help` ядра и оболочки **по умолчанию русский** (если файла нет), `lang en` переключает на английский; имена команд, флаги и API не переводятся. Вывод `help` больше не обрезается (буфер 8 КиБ); `LANG=en|ru` переопределяет язык оболочки в сессии
- Скриптовый shell: `NAME=value`, `$NAME`, `${NAME}`, `$?`, кавычки `'...'`/`"..."`, комментарии `#`, `;`, `&&`, `||`, `|`, `<`/`>`/`>>`, glob `*.txt`, файлы скриптов (`sh script`), builtins `true`, `false`, `sleep`, `test`/`[`; коды возврата дочерних задач ядра становятся `$?`

</td></tr>
</table>

## Архитектура

| Слой | Расположение | Примечания |
|------|--------------|------------|
| Загрузка | `boot/` | Точка входа Multiboot2, заглушки IDT; userland — initramfs-модуль (`user.img`) |
| Ядро | `kernel/` | Main, планировщик, syscall, VFS, ФС MOS |
| Драйверы | `kernel/drivers/` | видео, ввод, таймер, питание, PCI, хранение, сеть |
| Пользовательские программы | `user/` | Freestanding ELF (`hello`, `demo2/3`, `launcher`) |
| Документация | `docs/` | Driver manager, kernel API, syscall API, тесты сети |

## Требования

Сборка и запуск — **Linux или WSL**:

- `nasm`
- `gcc` / `g++` с поддержкой 32-битного multilib (`gcc-multilib`, `g++-multilib`)
- `binutils` (`ld`)
- `python3` (упаковывает `user/*.elf` в `iso/boot/user.img`)
- `e2fsprogs` (`mke2fs -d`, для установщика на диск)
- `grub-pc-bin` / `grub-common` (`grub-mkrescue`, `grub-mkimage`) и `xorriso`
- `qemu-system-i386` (для тестирования)

```bash
# Debian / Ubuntu
sudo apt install nasm gcc-multilib g++-multilib binutils python3 e2fsprogs grub-pc-bin xorriso qemu-system-x86
```

## Сборка

```bash
make            # собрать myos.iso
make check      # сборка + проверка артефактов
make clean
```

В Windows из папки проекта:

```bat
build.bat
```

**Результат:** `myos.iso`, `iso/boot/kernel.bin` и `iso/boot/user.img`.

User-программы (`user/*.elf`) упаковываются `tools/pack_user.py` в initramfs-модуль `iso/boot/user.img`. GRUB загружает его через `module2`, а ядро при загрузке распаковывает в `/tmp`; сами ELF больше не входят в образ ядра.

```bash
make install-disk # собрать dist/knitos-<version>-x86.img
make release      # + dist/knitos-<version>-{x86.iso,x86.img,kernel.bin,user.img} + SHA256SUMS
```

CI прогоняет `ci-smoke` на 128 и 512 МБ (`MEM_MB=...`), `ssh-smoke` на 256 МБ и `install-smoke`.

## Запуск в QEMU

```bash
qemu-system-i386 -cdrom myos.iso
```

С пользовательской сетью (RTL8139 — нужна для DHCP / ping / DNS / HTTP):

```bash
mkdir -p logs
qemu-system-i386 -cdrom myos.iso \
  -netdev user,id=net0 -device rtl8139,netdev=net0 \
  -serial file:logs/qemu-serial.log
```

С AHCI (SATA)-диском для постоянного хранения:

```bash
qemu-system-i386 -cdrom myos.iso \
  -drive file=myos.img,if=none,format=raw,id=disk0 \
  -device ich9-ahci,id=ahci0 -device ide-hd,drive=disk0,bus=ahci0.0 \
  -netdev user,id=net0 -device rtl8139,netdev=net0 \
  -serial file:logs/qemu-serial.log
```

Legacy IDE вместо AHCI:

```bash
qemu-system-i386 -cdrom myos.iso -drive file=myos.img,if=ide,index=0,media=disk \
  -netdev user,id=net0 -device rtl8139,netdev=net0 -serial file:logs/qemu-serial.log
```

Serial-вывод зеркалируется в `logs/qemu-serial.log` (баннер загрузки, команды оболочки, события драйверов, трассировка сети).

> **Хелперы для Windows:** `run-qemu.bat`, `run-qemu-ahci.bat`, `run-qemu-ide.bat`, `view-log.bat`.

## Установка на диск

`make install-disk` (или `make release`) создаёт `dist/knitos-<version>-x86.img` —
BIOS-загрузочный образ диска:

- MBR с GRUB `boot.img`/`core.img` (сектора 1..2047 — gap для GRUB);
- раздел 1 (ext2, с LBA 2048): `/boot/kernel.bin`, `/boot/user.img`,
  `/boot/grub/grub.cfg` и модули GRUB;
- раздел 2 (MBR-тип `0x7F`): raw MOS-ФС, форматируется при первом запуске.

Ядро в `fs_init()` находит раздел `0x7F` и работает с MOS-ФС через смещение;
диски без MBR сохраняют старую схему «ФС с сектора 0». Загрузка без ISO:

```bash
qemu-system-i386 -m 256 -display none -serial stdio -boot c \
  -drive file=dist/knitos-0.13.0-x86.img,if=none,format=raw,id=disk0 \
  -device ich9-ahci,id=ahci0 -device ide-hd,drive=disk0,bus=ahci0.0 \
  -netdev user,id=net0 -device rtl8139,netdev=net0
```

На Proxmox подключите `.img` как SATA-диск и укажите его загрузочным.
`tests/install-smoke.sh` проверяет GRUB-загрузку, форматирование при первом
старте и сохранность файла после перезагрузки.

## Первый запуск и вход

При старте KnitOS показывает экран входа:

```
KnitOS login: _
```

| Учётка | UID | Пароль |
|--------|-----|--------|
| `root`  | 0    | *(пустой — нажать Enter)* |
| `demo`  | 1000 | `demo` |

Пароль root можно задать командой `passwd root`. Учтите, что SSH-сервер не
принимает пустые пароли по сети, поэтому `root` сможет войти по SSH только
после задания пароля (или после добавления ключа `ssh-ed25519` в
`/root/.ssh/authorized_keys`; см. [docs/SSH.md](docs/SSH.md)). После входа приглашение показывает текущего пользователя:

```
root > _
demo > _
```

## Справочник команд

### Userland shell и coreutils

User shell поддерживает конвейеры (`|`), перенаправления `<`, `>` и `>>`
и ищет команды в `/tmp`, `/bin` и `/usr/bin` (`name.elf` или просто `name`).
Сначала выполняются builtins, затем userland ELF, затем команда консоли ядра
с тем же именем; поэтому, например, `mkdir`, `cp` и `stat` используют
описанные ниже userland-утилиты и работают в конвейерах.

| Команда | Описание |
|---------|----------|
| `mkdir [-p] dir...` | Создать каталоги (родительские — с `-p`) |
| `cp src dst` | Копировать файл; если `dst` — существующий каталог, получится `dst/basename(src)` |
| `mv src dst` | Переименовать/переместить файл (fallback copy+unlink на ФС без rename) |
| `stat file...` | Размер, режим, uid/gid, число ссылок и флаги |
| `chmod MODE file...` | Сменить биты прав (восьмеричный режим, например `600`) |
| `chown UID[:GID] file...` | Сменить владельца и группу (числовые ID) |
| `head [-n N] [file...]` | Первые N строк (по умолчанию 10) |
| `tail [-n N] [file...]` | Последние N строк (вход до 200 КиБ) |
| `wc [-l] [-w] [-c] [file...]` | Строки, слова, байты |
| `sort [-r] [-u] [file...]` | Лексикографическая сортировка строк; обратный порядок / уникальные |
| `uniq [-c] [file]` | Схлопнуть соседние одинаковые строки |
| `tee [-a] file...` | Копировать stdin в stdout и в файлы |
| `base64 [-d] [file]` | Base64 encode/decode |
| `sha256sum [file...]` | SHA-256 в hex (потоково) |
| `lang [en\|ru]` | Показать или выбрать язык справки (`/etc/locale`; запись — от root) |

`cp` не рекурсивный; `tail`, `sort`, `uniq` и `base64` читают вход до
200 КиБ. Userland-бинарники — отдельные freestanding ELF, упакованные в
`boot/user.img`.

### Поиск, ссылки и текст

| Команда | Описание |
|---------|----------|
| `find [path...] [-name PATTERN] [-type f\|d]` | Рекурсивно печатать подходящие пути (шаблоны `*`/`?`) |
| `ln [-s] target link` | Жёсткая ссылка или symlink (`-s`; цель приводится к абсолютному пути) |
| `readlink link` | Показать цель symlink |
| `cut -d DELIM -f LIST [file]` | Выбрать поля; `LIST` понимает `1,3` и `2-4` |
| `tr [-d] [-s] SET1 [SET2]` | Замена байтов (`a-z A-Z`), удаление (`-d`), сжатие повторов (`-s`) |
| `xxd [file]` | Hex + ASCII дамп (без обратного режима) |
| `seq [first [step]] last` | Последовательность целых чисел |
| `basename path` / `dirname path` | Базовое имя / каталог пути |

### Архивы, сжатие и лимит 32 КиБ

| Команда | Описание |
|---------|----------|
| `tar cf archive [-C dir] paths...` | Создать несжатый ustar-архив; `-` — stdout |
| `tar tf archive` / `tar xf archive [-C dir]` | Список / распаковка; `-` — stdin |
| `gzip [-c] [-k] [-1..-9] [file...]` | Сжать gzip-член (file → `file.gz`; `-c`/без файла → stdout) |
| `gunzip [-c] [-k] [file.gz...]` | Распаковать (file.gz → file; `-c`/без файла → stdout) |
| `zcat file.gz` | Распаковать в stdout |
| `zip [-r] archive.zip files...` | Создать ZIP (каталоги рекурсивно, deflate + data descriptors) |
| `unzip [-l] [-d dir] archive.zip` | Список или распаковка stored/deflated ZIP |

`tar` сам не сжимает; для `.tar.gz` используются конвейеры:

```sh
tar cf - dir | gzip > dir.tar.gz
gunzip < dir.tar.gz | tar xf -
```

`tar` сохраняет обычные файлы и каталоги (symlinks и extended/PAX-метаданные
пропускаются); `gunzip` обрабатывает один gzip-член и проверяет CRC/ISIZE;
`unzip` поддерживает stored/deflated записи, без шифрования и ZIP64. Пути при
распаковке `tar`/`unzip` проверяются (абсолютные пути и компоненты `..`
отклоняются). RAMFS теперь динамический и допускает файлы до 512 КиБ, поэтому
встроенный Lua помещается; маленькие утилиты по-прежнему держат ELF меньше
32 КиБ и линкуют только компрессор или декомпрессор.

### Система и сессии

| Команда | Описание |
|---------|----------|
| `help` / `?` | Список всех команд |
| `version` | Имя ядра, версия, сборка |
| `date` / `setdate` / `settime` | Время RTC |
| `ps` / `kill <pid>` | Задачи |
| `reboot` / `shutdown` / `poweroff` | Питание |
| `acpi` | Информация об ACPI / S5 |
| `sessions` | Список консольных сессий |
| `newsession <name>` | Создать независимую сессию |
| `session <n>` | Переключиться на сессию *n* |
| `clear` / `echo` / `log [off\|err\|info\|debug]` | Консоль и логирование |

### Файловая система

| Команда | Описание |
|---------|----------|
| `ls [-l] [-a] [path]` | Список каталога |
| `cd` / `pwd` | Сменить / показать каталог |
| `cat <file>` / `write <file> <text>` | Чтение / создание файла |
| `rm [-r] <path>` / `cp` / `mv` / `ln [-s]` | Операции с файлами |
| `mkdir [-p]` / `touch` / `stat` / `du` / `df` | Каталоги и метаданные |
| `nano <file>` | Полноэкранный редактор (`^O` — сохранить, `^X` — выход) |
| `find [path] [-name P] [-type f\|d]` | Поиск |
| `disk` / `mount` / `fsck` / `sync` | Хранение |

### Пользователи и права

| Команда | Описание |
|---------|----------|
| `login [user]` / `logout` | Вход / выход из сессии |
| `whoami` / `id` / `users` / `groups [user]` | Идентификация |
| `useradd <name> [uid]` | Создать пользователя (+ домашний каталог) |
| `userdel <name>` | Удалить пользователя |
| `usermod <name> [newname] [uid] [gid]` | Изменить пользователя |
| `passwd [user]` | Задать пароль (скрытый ввод) |
| `groupadd <name> [gid]` | Создать группу |
| `su [user]` | Сменить пользователя |
| `chmod <mode> <path>` / `chown <uid>` / `chgrp <gid>` | Права доступа |

### Сеть

| Команда | Описание |
|---------|----------|
| `network` / `ifconfig` | Состояние интерфейса |
| `dhcp` / `network static <ip> [gw] [dns] [mask]` | Настройка IP |
| `ping <host> [count]` | ICMP echo |
| `traceroute <host>` | Трассировка пути по TTL |
| `tcpdump [count] [tcp\|udp\|icmp\|ip] [port N] [host IP]` | Захват фреймов |
| `dns` / `dns <host>` | DNS-сервер / резолв |
| `arp` / `route [ip]` / `netstat` / `ports` | Таблицы |
| `udp` / `tcp` / `udplisten` / `tcp listen` | Отправка / прослушивание |
| `httpserver [port] [max]` | HTTP/1.1 статический сервер |
| `httpget <host> [path]` | HTTP-клиент |
| `socktest tcp\|udp <port>` | Тест Socket API |

**Клавиатура:** `Up`/`Down` — история · `Tab` — автодополнение (2× список, 3× перебор) · `Left`/`Right`/`Home`/`End` — курсор · `Ctrl+C` — отмена · `Ctrl+L` — очистка.

## Публикация сайта

Boot-сервис `httpd` раздаёт статические файлы из `/www` на порту 8080.
Владелец `/www` — `demo`, поэтому обычный пользователь может публиковать
файлы через SFTP/`scp` или редактировать их через `nano /www/index.html`.

Шаблон нужно **собрать до загрузки**. Исходные шаблоны на SCSS/Sass/TypeScript
(например, Cruip «Solid») требуют сборки на машине разработчика
(`npm install` / `npm run build`); загружайте готовый `index.html` вместе со
скомпилированными ассетами (`dist/css`, `dist/js`, `dist/images`,
`dist/fonts`, …) и сохраняйте структуру каталогов. `httpd` в KnitOS только
раздаёт существующие файлы — сборки и листинга каталогов у него нет.

```bash
# из каталога с ГОТОВЫМ сайтом (index.html + dist/)
scp -P 22 -r ./index.html ./dist demo@<guest-ip>:/www/
curl -I http://<guest-ip>:8080/
```

Если страница показывает сырой текст вроде `// Font-size + Line-height ...`
или `@mixin ...`, значит под именем `index.html` загружен SCSS-исходник, а не
HTML. Проверьте: `curl http://<guest-ip>:8080/ | head`; локальные ссылки вроде
`dist/css/style.css` должны существовать в `/www/dist/`. Сервер отдаёт
корректные MIME-типы для HTML, CSS, JS, JSON, SVG, изображений, шрифтов
WOFF2/WOFF/TTF/OTF, WebAssembly и видео.

## Тестирование и CI

Непрерывная интеграция собирает ядро и ISO при каждом push / pull request через workflow в [`.github/workflows/c-cpp.yml`](.github/workflows/c-cpp.yml):

```bash
make clean && make -j"$(nproc)"     # чистая сборка
make check                          # проверка kernel.bin + myos.iso
```

Собранный `myos.iso` выгружается как артефакт workflow.

CI также **загружает ISO в QEMU** (без экрана, serial через stdio) и запускает
[`tests/ci-smoke.sh`](tests/ci-smoke.sh): вход по serial-консоли, проверка shell,
`autotest vga` / `autotest keyboard` / `autotest fs`, границы прав по uid
(`runelf sectest`: проверки ring3 → ring0) и проверка пароля (PBKDF2):

```bash
tests/ci-smoke.sh              # сборка + прогон (нужны qemu-system-i386, python3)
tests/ci-smoke.sh --skip-build # использовать уже собранный myos.iso
```

[`tests/ssh-smoke.sh`](tests/ssh-smoke.sh) поднимает тот же ISO с user-mode
сетью и проверяет SSHv2-сервер хост-клиентом OpenSSH: вход по паролю и по
открытому ключу, миграцию legacy FNV→PBKDF2, управление ключами `sshkey`,
отказ неверным паролям/ключам, лимит попыток аутентификации, параллельные
сессии, 64-КБ передачи `sftp`/`scp` и удалённые файловые операции,
публикацию страниц в `/www` под `demo` и их раздачу boot-сервисом `httpd`
на :8080 (включая вложенные CSS/SVG/WOFF2 с корректным Content-Type),
пользовательские инструменты (`ls -l`, `grep`, `rmdir`, `date`,
интерактивное редактирование и сохранение в `nano` через PTY),
userland coreutils и перенаправления/конвейеры shell, архивы
(`tar`/`gzip`/`gunzip`/`zcat`/`zip`/`unzip`, включая проверку host-клиентом),
поиск/ссылки/текст (`find`, `ln`, `readlink`, `cut`, `tr`, `xxd`, `seq`,
`basename`, `dirname`), скриптовые возможности shell (переменные, кавычки,
`&&`/`||`, `$?`, glob, файлы скриптов, `test`/`[`), переключение языка
(`lang ru`/`lang en`, `LANG` в сессии, русский `help`), интерактивную сессию
после 70 с простоя, целостность вывода ~20 КБ,
сохранение ключа хоста после перезагрузки и опции `sshd.conf` (порт, баннер,
отключение пароля/root, `MaxSessions`) (нужен OpenSSH client: `ssh`, `sftp`,
`scp`, `ssh-keygen`):

```bash
tests/ssh-smoke.sh              # сборка + прогон
tests/ssh-smoke.sh --skip-build # использовать уже собранный myos.iso
```

В Windows есть сквозной автотест (QEMU → serial → `autotest network` → HTTP):

```bat
tests\auto-test.bat
```

Логи: `logs/auto-test.log`, `logs/qemu-serial.log`. См. [docs/NETWORK_TESTS.md](docs/NETWORK_TESTS.md).

## Документация

- [Архитектура KnitOS](docs/ARCHITECTURE.ru.md) ([in English](docs/ARCHITECTURE.md))
- [Языковая политика](docs/LANGUAGE_POLICY.ru.md) ([in English](docs/LANGUAGE_POLICY.md))
- [Глоссарий](docs/GLOSSARY.ru.md) ([in English](docs/GLOSSARY.md))
- [Файловая система MOS](docs/FS.ru.md) ([in English](docs/FS.md))
- [Driver manager](docs/DRIVER_MANAGER.md)
- [Kernel API](docs/KERNEL_API.md)
- [Syscall API](docs/SYSCALL_API.md)
- [Network tests](docs/NETWORK_TESTS.md)
- [SSH-сервер](docs/SSH.md)

## Лицензия

Распространяется под лицензией **GNU General Public License v3.0** — см. [LICENSE](LICENSE).
