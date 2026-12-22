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