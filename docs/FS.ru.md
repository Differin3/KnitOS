# Файловая система MOS в KnitOS

## Обзор

MOS (магия `0x4D4F5320` / `"MOS "`) — нативная дисковая файловая система
KnitOS. **Версия формата на диске — 3**: настоящие inode и записи каталогов,
выделение extents, ordered journal (сначала данные, затем метаданные),
page cache и работа через VFS + ramfs.

Старые образы v1/v2 **пересоздаются** при загрузке, если раскладка/версия не
совпадает (в serial-логе: `old/invalid MOS layout — recreating`).

## Раскладка (v3)

| Область | Описание |
|---------|----------|
| LBA 0 | Суперблок (`fs_boot_sector`, версия 3) |
| `inode_table_sector`… | Таблица inode (`FS_MAX_INODES` = 1024) |
| `free_bitmap_sector`… | Битмап свободных секторов |
| `log_start_sector`… | Журнал (заголовок транзакции + до 32 секторов данных) |
| данные… | Содержимое файлов/каталогов, indirect extent-блоки, xattr |

Корневой inode — **1** (`FS_ROOT_INO`). Каталоги хранят упакованные dirents
(`ino` + `namelen` + `name`).

### Inode

- `mode`, `uid`, `gid`, `nlink`, `size`, `atime`/`mtime`/`ctime`, `parent`;
- флаги: файл / каталог / symlink / fifo / sock / blk / chr
  (+ зарезервированный `COMPRESSED`);
- **4 прямых extent** `{lba,count}` + необязательный сектор **indirect**
  extent;
- короткая цель symlink в `symlink_inline` (иначе — через data extents);
- необязательный `xattr_lba`.

## Журнал (ordered)

1. Записываются новые **данные** (allocate-on-write для роста/перезаписи).
2. Логируются и фиксируются **метаданные** (кусок inode-таблицы + битмап).
3. При монтировании, если `log_next != 0`, `fs_recover()` воспроизводит
   журнал и очищает его.

## fsck

`fs_fsck(repair)` восстанавливает согласованность битмапа, исправляет `nlink`
по dirents и удаляет осиротевшие inode при восстановлении. Вызывается при
монтировании после recovery. Маркеры: `fsck_ok` / `fsck_repaired`.

## Page cache

[`kernel/fs_cache.*`](../kernel/fs_cache.cpp): 256 слотов по 512 байт, dirty
и LRU-подобное вытеснение; `fs_sync()` / `fs_cache_sync()` сбрасывают данные.
Ввод-вывод MOS идёт через кэш.

## Жёсткие ссылки / атрибуты

- `fs_link` / unlink с настоящим `nlink`;
- `chmod` / `chown` и проверка uid (uid 0 обходит проверки);
- минимальные xattr (`fs_setxattr` / `fs_getxattr`).

## VFS / монтирование

- MOS на `/`;
- **ramfs** на `/tmp` (`FS_TYPE_RAMFS`); 64 узла, данные файлов динамические
  (куча ядра), файл не больше 524288 байт;
- слой открытых файлов: `O_EXCL`, `openat`, `dup`, `fcntl`, `getdents`,
  `fsync`;
- системные вызовы: `SYS_DUP`, `SYS_LINK`, `SYS_OPENAT`, `SYS_GETDENTS`,
  `SYS_MMAP_RO` (загрузка в буфер);
- относительные пути разрешаются относительно cwd задачи (включая `stat`,
  `chmod`, `chown`, `link`, `rename`, `symlink`).

## Shell

`ls`, `cat`, `write`, `mkdir [-p]`, `rm [-r]`, `mv`, `cp`, `ln` / `ln -s`,
`stat`, `chmod`, `chown`, `touch`, `df`, `du`, `sync`, `mount`, `fsck`,
`nano`, `find`.

## Ограничения

- 1024 inode, несколько extents (фрагментация допустима), имена ≤ 255 байт;
- полного прозрачного сжатия пока нет (`FS_FLAG_COMPRESSED` зарезервирован);
- `mmap` RO — упрощённая загрузка в heap, а не page-fault mapping.

## Autotest

`autotest fs` проверяет mkdir, R/W, rename, truncate, symlink, hardlink,
journal, cache sync, fd/lseek, O_EXCL, ramfs `/tmp`, getdents, удаление.
Маркеры: `fs_ok`, `symlink_ok`, `journal_ok`, `fd_file_ok`, `extent_ok`,
`hardlink_ok`, `fsck_ok`, `cache_ok`, `o_excl_ok`, `mount_tmp_ok`,
`getdents_ok`.
