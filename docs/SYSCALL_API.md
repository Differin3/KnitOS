# Системные вызовы (int 0x80)

## Общие сведения
- Прерывание: `int 0x80`.
- Регистры при вызове:
  - `eax` — номер вызова.
  - `ebx` — arg1, `ecx` — arg2, `edx` — arg3, `esi` — arg4.
- Возврат: `eax` — код возврата (`0` или `>=0` успех, `<0` ошибка).
- Структура аргументов в ядре: `struct syscall_args { arg0..arg4 }` (`syscall.h`).

## Доступные вызовы
- `SYS_READ (0)` — чтение из устройства.
  - args: `device_id`, `buffer`, `size`, `offset`.
  - offset для блочных устройств трактуется как LBA.
- `SYS_WRITE (1)` — запись в устройство.
  - args: `device_id`, `buffer`, `size`, `offset`.
- `SYS_OPEN (2)` — открыть файл (простейший интерфейс).
  - args: `filename (char*)`, `file_size (uint32_t*)`.
- `SYS_CLOSE (3)` — не реализован (заглушка). Всегда возвращает 0. Таблица открытых файловых дескрипторов пока отсутствует.
- `SYS_IOCTL (4)` — управление устройством.
  - args: `device_id`, `cmd`, `arg`.
  - cmd/arg определяются драйвером; для storage cmd=0 возвращает размер диска (uint32_t*).
  - **Только из ring0**: `arg` — произвольный указатель, который драйвер может читать/писать,
    поэтому из пользовательского режима вызов возвращает `-1`.
- `SYS_DEVICE_LIST (5)` — получить список устройств указанного типа.
  - args: `driver_type`, `struct driver* out`, `max_count`.
  - возвращает количество записанных элементов.
- `SYS_DEVICE_INFO (6)` — получить информацию об устройстве по ID.
  - args: `device_id`, `struct driver* info`.
  - возвращает 0/ -1.

### Сокеты (Socket API)

- `SYS_SOCKET (7)` — создать сокет.
  - args: `domain` (AF_INET=2), `type` (SOCK_STREAM=1 / SOCK_DGRAM=2), `protocol` (0).
  - возвращает fd (0..31) или -1.
- `SYS_BIND (8)` — привязать локальный порт.
  - args: `fd`, `struct sockaddr_in*`.
  - `sockaddr_in`: `{ sin_family, sin_port, sin_addr }` (порт в host byte order).
- `SYS_LISTEN (9)` — слушать TCP (только SOCK_STREAM).
  - args: `fd`, `backlog`.
- `SYS_ACCEPT (10)` — принять TCP-соединение.
  - args: `fd`, `timeout_ms`.
  - возвращает новый fd клиента или -1.
- `SYS_CONNECT (11)` — подключиться (TCP) или задать peer (UDP).
  - args: `fd`, `struct sockaddr_in*`, `timeout_ms`.
- `SYS_SEND (12)` — отправить данные.
  - args: `fd`, `buffer`, `len`.
- `SYS_RECV (13)` — принять данные.
  - args: `fd`, `buffer`, `len`, `timeout_ms`.
  - возвращает число байт, 0 при таймауте, -1 при ошибке.
- `SYS_SOCK_CLOSE (14)` — закрыть сокет.
  - args: `fd`.

Перед сетевыми вызовами нужен IP (`dhcp` или `network static`). В shell: `socktest tcp|udp <port>`.

### Процессы (M1)

- `SYS_FORK (37)` — создать процесс-клон (deep-copy адресного пространства).
  - возвращает 0 в ребёнке и pid ребёнка в родителе.
- `SYS_WAIT (38)` — дождаться завершения ребёнка.
  - args: `pid` (-1 = любой), `int* status`.
- `SYS_PIPE (39)` — создать канал.
  - args: `int fds[2]` (fds[0]=чтение, fds[1]=запись).
- `SYS_DUP2 (40)` — дублировать fd.
- `SYS_GETPID (41)`, `SYS_GETPPID (46)`, `SYS_GETGID (44)`, `SYS_SETGID (45)`.
- `SYS_TIME (64)` — вернуть Unix-время из RTC (секунды, 31 бит); используется
  libc/Lua (`os.time`, `os.date`).
- `SYS_GETLANG (62)` — вернуть язык сообщений задачи: 0 (`en`) или 1 (`ru`);
  поле наследуется через `fork`/`exec`. `SYS_SETLANG (63)` — arg `0|1`,
  установить язык текущей задачи (shell синхронизирует его из `LANG`/
  `/etc/locale` перед запуском внешних утилит).
- `SYS_EXECVE (43)` — заменить образ: args `path`, `char* argv[]`,
  `char* envp[]` (до 16 строк; строки argv — до 1023 байт). Ядро копирует
  `envp` на user-стек, `crt0` передаёт его третьим аргументом `main`; shell
  импортирует окружение и экспортирует его дочерним процессам.

### PTY (M2)

- `SYS_PTY_OPEN (47)` — создать псевдотерминал.
  - args: `int fds[2]` (fds[0]=мастер, fds[1]=slave).
  - мастер пишет ввод программы (с эхо и line discipline), читает её вывод;
    slave используется программой как stdin/stdout.
- `SYS_ISATTY (48)` — args: `fd`; возвращает 1 для tty (PTY или консоль).

В shell: `ptyrun argtest|ptytest` — запуск программы с stdio на slave-конце PTY;
набор текста идёт в программу, Ctrl+C прерывает её.

### Проверка пароля
- `SYS_AUTH_CHECK (54)` — args: `const char* user`, `const char* password`.
  - возвращает `1` при совпадении, `0`/`-1` иначе.
  - хеш в `/etc/shadow` — **PBKDF2-HMAC-SHA256** (128-битная соль из CSPRNG,
    60 000 итераций, 32-байтный хеш, сравнение за постоянное время);
    старые записи формата FNV-1a ещё читаются и при первом успешном входе
    автоматически перехешируются в PBKDF2; новые создаются только как PBKDF2.

### Файлы, процессы и сокеты (55–58)
- `SYS_MKDIR (55)` — args: `const char* path`; создать каталог. Права
  проверяет ФС (нужна запись в родительский каталог); для `/tmp` (ramfs)
  ограничений нет.
- `SYS_REAP (56)` — неблокирующий сбор зомби: возвращает pid завершившегося
  ребёнка или `0`; в user space — `sys_reap()`.
- `SYS_CHILD_COUNT (57)` — число живых (не `TASK_ZOMBIE`) дочерних задач
  текущей задачи; в user space — `sys_child_count()`.
- `SYS_RENAME (58)` — args: `const char* oldpath`, `const char* newpath`;
  переименование/перенос в MOS-ФС (проверяются права записи в оба каталога);
  в user space — `sys_rename()`.
- **Сокеты как fd**: `SYS_SOCKET` теперь возвращает пользовательский fd
  (слот fd-таблицы), а `SYS_BIND/LISTEN/ACCEPT/CONNECT/SEND/RECV/SOCK_CLOSE`
  принимают именно его; ядро транслирует fd → индекс сокета. `accept`
  регистрирует принятый сокет в fd-таблице вызывающей задачи. На каждую
  fd-ссылку ведётся `refs`; `fork`/`dup2` её увеличивают, `close` уменьшает,
  и сокет закрывается только при переходе `1 → 0`. Ядровые сокеты, не
  попавшие в fd-таблицы (`refs == 0`), закрываются по `owner_pid`.

### Неблокирующее чтение и ссылки (59–61)
- `SYS_READ_NB (59)` — args: `fd`, `buf`, `len`; неблокирующее чтение
  (PTY slave/консоль); в user space — `sys_read_nb()`.
- `SYS_SYMLINK (60)` — args: `const char* target`, `const char* linkpath`;
  создать symlink. `linkpath` разрешается относительно cwd; цель хранится
  как передана (в `ln -s` относительная цель приводится к абсолютной).
- `SYS_READLINK (61)` — args: `const char* path`, `char* buf`, `unsigned long cap`;
  вернуть длину цели symlink и записать её с NUL-терминатором в `buf`
  (не более `cap-1` байт).

### Криптография (`SYS_CRYPTO`, 49)
- Аргумент — `struct kcrypto_req` (см. `user/syscall.h`), операции:
  `KC_SHA256`, `KC_HMAC_SHA256`, `KC_AEAD_ENC`, `KC_AEAD_DEC`, `KC_X25519`,
  `KC_RANDOM`, `KC_ED25519_KEYGEN`, `KC_ED25519_SIGN`, `KC_ED25519_VERIFY`,
  `KC_CHACHA20`, `KC_POLY1305`.
- Входные/выходные буферы — до **32 КиБ** (33024 байта), этого хватает на
  32-КБ SSH-пакеты. `KC_ED25519_VERIFY` (11): `in1` = pubkey (32),
  `in2` = подпись (64), `in3` = сообщение; возвращает `1` (верна), `0`
  (неверна) или `-1` (ошибка). В user space — `kc_ed25519_verify()`.

### Границы доверия ring3 → ring0
- `SYS_KCMD (50)` выполняет команду консольного shell **с uid/gid вызывающей задачи**,
  поэтому root-only команды (`useradd`, `chown`, …) для обычного пользователя
  отвечают `permission denied`. Интерактивные и меняющие сессию команды
  (`login`, `logout`, `su`, `sessions`, `session`, `newsession`, `reboot`,
  `shutdown`, `poweroff`, `tcpdump`, `nano`, `ftop`) через него недоступны.
- `SYS_KILL (42)` — только задачи с тем же uid (root может любые).
- `SYS_IOCTL (4)` и `SYS_MMAP_RO (29)` — только из ring0, из ring3 возвращают `-1`
  (настоящего `mmap` пока нет).
- `SYS_READ` для устройств (fd не файл/пайп/PTY) читает в буфер ядра и копирует
  результат в пользовательский буфер; сырой указатель в драйвер не передаётся.

## Примеры вызова (ассемблер userland)
```asm
; Пример: прочитать 1 сектор с LBA0 в буфер buf
mov eax, 0          ; SYS_READ
mov ebx, 1          ; device_id (например nvme0/ahci0)
mov ecx, buf        ; buffer
mov edx, 512        ; size
mov esi, 0          ; offset (LBA)
int 0x80
; eax = результат (512 при успехе, <0 при ошибке)
```

```asm
; Пример: TCP connect + send (упрощённо)
; sockaddr_in: family=2, port=80, addr=0x0100007F (127.0.0.1)
mov eax, 7          ; SYS_SOCKET
mov ebx, 2          ; AF_INET
mov ecx, 1          ; SOCK_STREAM
mov edx, 0
int 0x80
; eax = fd

mov eax, 11         ; SYS_CONNECT
mov ebx, eax        ; fd (сохранить fd отдельно в реальном коде)
mov ecx, sockaddr
mov edx, 5000       ; timeout_ms
int 0x80
```

```asm
; Пример: получить список storage устройств (до 4 штук)
mov eax, 5          ; SYS_DEVICE_LIST
mov ebx, 0          ; DRIVER_STORAGE
mov ecx, devices    ; struct driver out[]
mov edx, 4          ; max_count
int 0x80
; eax = число найденных устройств
```

## Обработчик в ядре
- Ассемблер: `boot/interrupts.asm` — сохраняет регистры, формирует `syscall_args`, вызывает `syscall_handler`.
- Ядро: `kernel/syscall.cpp` — маршрутизирует вызовы и использует `driver_manager` / `fs`.

