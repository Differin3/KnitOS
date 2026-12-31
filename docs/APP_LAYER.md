# Прикладной слой KnitOS

## Пакеты (`pkg`)

Локальный репозиторий находится в `/pkg/repo`:

- `index` — строки `name version sha256 description`;
- `<name>.pkg` — один исполняемый файл (ELF или скрипт), устанавливается в
  `/usr/bin/<name>.elf`;
- `/pkg/installed` — база установленных пакетов (`name version`).

```sh
pkg list
pkg installed
pkg info NAME
pkg verify
pkg install NAME
pkg remove NAME
pkg update
```

`install` и `verify` считают SHA-256 содержимого через kernel crypto и
отказываются устанавливать/принимать пакет с несовпавшим хешем. Имена
пакетов ограничены `[A-Za-z0-9_.+-]`; `..` запрещён.

Пример создания пакета для теста:

```sh
mkdir -p /pkg/repo /usr/bin
cp /tmp/hello.elf /pkg/repo/hello2.pkg
H=$(sha256sum /pkg/repo/hello2.pkg | cut -d' ' -f1)
echo "hello2 1.0 $H Hello package" > /pkg/repo/index
pkg install hello2
hello2
pkg remove hello2
```

Репозиторий локальный; сетевой загрузчик и полноценные зависимости пока не
реализованы (следующий шаг прикладного слоя).

## Конфигурация (`config`)

`config` редактирует файлы `KEY=VALUE` (комментарии `#` и порядок строк
сохраняются):

```sh
config get /etc/app.conf title
config set /etc/app.conf title KnitOS
config unset /etc/app.conf title
config list /etc/app.conf
```

## Сервисы (`systemctl`)

Пользовательский `systemctl` — обёртка над менеджером сервисов ядра
(`SYS_KCMD`), доступная из скриптов и SSH:

```sh
systemctl list
systemctl restart httpd
systemctl enable sshd
systemctl disable ksshd
```

Сервисы (`sshd`, `httpd`, `ksshd`) и их состояние регистрируются ядром при
загрузке; `enable/disable` сохраняют конфигурацию через `service_save_config()`.

## Дальше

- HTTPS/TLS для httpd (TLS 1.3: X25519 + ChaCha20-Poly1305 + SHA-256).
- Сетевой репозиторий пакетов и подписи индекса.
- Дополнительные приложения (утилиты работы с сетью/текстом).
