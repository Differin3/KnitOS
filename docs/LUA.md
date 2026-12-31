# Lua 5.4 в KnitOS

В образ встроен **Lua 5.4.8** (`/tmp/lua.elf`, ~175 КиБ) с freestanding-libc
поверх syscall'ов KnitOS. Исходники лежат в `third_party/lua-5.4.8/src`,
совместимость — в `user/lua/`.

## Запуск

```sh
lua -v
lua -e 'print("hello", 1 + 2, 2^10)'
lua /tmp/prog.lua arg1 arg2
lua < /tmp/prog.lua
```

Поддерживаются `-e chunk`, `-v`, `--`, имя скрипта и аргументы (таблица `arg`,
`arg[0]` — скрипт). Без скрипта и `-e` интерпретатор читает программу из stdin.

Библиотеки: `base`, `table`, `string`, `math`, `utf8`, `coroutine`, `io`, `os`,
`debug`. Модуль `package`/`require` и динамическая загрузка C-модулей
отключены (нет `dlopen`); `os.execute` возвращает `-1`. Числа — 64-битные
целые и `double`, как в стандартной Lua 5.4.

Пример работы с файлами и окружением:

```lua
local f = io.open("/tmp/lua_test.txt", "w")
f:write("hello lua")
f:close()
print(io.open("/tmp/lua_test.txt"):read("a"))
print(os.getenv("LANG"))
```

## CGI в httpd

`httpd` (порт 8080) запускает любой файл `*.lua` из `/www` как CGI:

1. скрипт получает окружение `GATEWAY_INTERFACE=CGI/1.1`,
   `REQUEST_METHOD`, `QUERY_STRING`, `SCRIPT_NAME`, `SCRIPT_FILENAME`,
   `SERVER_PROTOCOL`, `SERVER_SOFTWARE`, `REMOTE_ADDR`;
2. stdout скрипта захватывается через pipe и становится HTTP-ответом;
   stderr уходит в `/dev/null`;
3. если скрипт печатает `Content-Type: ...`, httpd добавляет к ответу
   `HTTP/1.1 200 OK`; строка `HTTP/...` из скрипта передаётся как есть.

Пример `/www/cgi-bin/hello.lua`:

```lua
local qs = os.getenv("QUERY_STRING") or ""
print("Content-Type: text/plain\r\n\r\nhello " .. qs)
```

Проверка:

```sh
curl 'http://knitos:8080/cgi-bin/hello.lua?x=1'
# hello x=1
```

CGI-скрипт выполняется с uid `httpd` (1000, `demo`), поэтому файлы под
`/www` должны быть доступны на чтение этому пользователю.

## Ограничения

- Нет JIT и загрузки бинарных Lua-модулей.
- Память процесса — арена `user/lib/stdlib.c` (256 КиБ): рассчитана на
  короткие CGI/скрипты; большие объёмы данных лучше обрабатывать частями.
- `lua_close` в CLI намеренно не вызывается: процесс завершается сразу после
  скрипта, чтобы не платить за O(n²) обход маленькой кучи на выходе.
