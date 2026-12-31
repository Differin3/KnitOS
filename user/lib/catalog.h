/* Shared EN/RU message catalog for userland utilities.
   The active language comes from the per-task kernel field set by the shell
   (LANG=... or /etc/locale) and inherited through fork/exec. */
#ifndef USER_LIB_CATALOG_H
#define USER_LIB_CATALOG_H

enum u_message_id {
    U_MSG_USAGE = 0,
    U_MSG_FAILED,
    U_MSG_NOT_FOUND,
    U_MSG_IS_DIR,
    U_MSG_NOT_DIR,
    U_MSG_CANNOT_OPEN,
    U_MSG_READ_FAILED,
    U_MSG_WRITE_FAILED,
    U_MSG_EXISTS,
    U_MSG_INVALID,
    U_MSG_MISSING_ARG,
    U_MSG_OUT_OF_MEMORY,
    U_MSG_PERMISSION,
    U_MSG_SAME_FILE,
    U_MSG_BAD_ARCHIVE,
    U_MSG_CORRUPT,
    U_MSG_NO_DATA,
    U_MSG_UNSUPPORTED,
    U_MSG_CANNOT_REMOVE,
    U_MSG_CANNOT_CREATE,
    U_MSG_COUNT
};

static inline int u_lang_ru(void) {
    return sys_getlang() != 0;
}

static inline const char* u_msg(int id) {
    static const char* const en[U_MSG_COUNT] = {
        "usage", "failed", "not found", "is a directory", "is not a directory",
        "cannot open", "read failed", "write failed", "already exists",
        "invalid argument", "missing operand", "out of memory",
        "permission denied", "same file", "bad archive", "corrupted",
        "no data", "not supported", "cannot remove", "cannot create"
    };
    static const char* const ru[U_MSG_COUNT] = {
        "использование", "ошибка", "не найдено", "это каталог", "не каталог",
        "не удалось открыть", "ошибка чтения", "ошибка записи", "уже существует",
        "неверный аргумент", "не указан аргумент", "недостаточно памяти",
        "нет доступа", "тот же файл", "повреждённый архив", "данные повреждены",
        "нет данных", "не поддерживается", "не удалось удалить", "не удалось создать"
    };
    if (id < 0 || id >= U_MSG_COUNT) return "?";
    return (u_lang_ru() ? ru : en)[id];
}

/* Utility message templates. printf()/snprintf() translate the *format*
   string, not user data, so arguments (file names, patterns) are never
   rewritten by the catalog. */
struct u_fmt_pair { const char* en; const char* ru; };

static inline const char* u_translate_fmt(const char* fmt) {
    if (!fmt || !u_lang_ru()) return fmt;
    static const struct u_fmt_pair tbl[] = {
        {"usage: base64 [-d] [file]\n", "использование: base64 [-d] [file]\n"},
        {"base64: %s: cannot open\n", "base64: %s: не удалось открыть\n"},
        {"base64: %s: file too large or read error\n", "base64: %s: файл слишком велик или ошибка чтения\n"},
        {"base64: invalid character\n", "base64: неверный символ\n"},
        {"base64: truncated input\n", "base64: обрезанный ввод\n"},
        {"usage: basename path\n", "использование: basename path\n"},
        {"usage: chmod MODE file...\n", "использование: chmod MODE file...\n"},
        {"chmod: %s: failed\n", "chmod: %s: ошибка\n"},
        {"chmod: bad mode: %s\n", "chmod: неверный режим: %s\n"},
        {"usage: chown UID[:GID] file...\n", "использование: chown UID[:GID] file...\n"},
        {"chown: %s: failed\n", "chown: %s: ошибка\n"},
        {"chown: %s: not found\n", "chown: %s: не найдено\n"},
        {"chown: bad uid: %s\n", "chown: неверный uid: %s\n"},
        {"chown: bad uid:gid: %s\n", "chown: неверный uid:gid: %s\n"},
        {"usage: cp src dst\n", "использование: cp src dst\n"},
        {"cp: %s: not found\n", "cp: %s: не найдено\n"},
        {"cp: %s and %s are the same file\n", "cp: %s и %s — один и тот же файл\n"},
        {"cp: cannot open %s\n", "cp: не удалось открыть %s\n"},
        {"cp: cannot create %s\n", "cp: не удалось создать %s\n"},
        {"cp: write error on %s\n", "cp: ошибка записи в %s\n"},
        {"usage: cut -d DELIM -f LIST [file]\n", "использование: cut -d DELIM -f LIST [file]\n"},
        {"usage: dirname path\n", "использование: dirname path\n"},
        {"usage: find [path...] [-name PATTERN] [-type f|d]\n", "использование: find [path...] [-name PATTERN] [-type f|d]\n"},
        {"find: -type must be f or d\n", "find: -type должен быть f или d\n"},
        {"usage: gunzip [-c] [-k] [file.gz...]\n", "использование: gunzip [-c] [-k] [file.gz...]\n"},
        {"usage: gzip [-c] [-k] [-1..-9] [file...]\n", "использование: gzip [-c] [-k] [-1..-9] [file...]\n"},
        {"head: %s: cannot open\n", "head: %s: не удалось открыть\n"},
        {"head: %s: read error\n", "head: %s: ошибка чтения\n"},
        {"head: -n needs a number\n", "head: для -n нужно число\n"},
        {"head: bad number: %s\n", "head: неверное число: %s\n"},
        {"usage: ln [-s] target link\n", "использование: ln [-s] target link\n"},
        {"usage: mkdir [-p] dir...\n", "использование: mkdir [-p] dir...\n"},
        {"mkdir: %s: failed\n", "mkdir: %s: ошибка\n"},
        {"usage: mv src dst\n", "использование: mv src dst\n"},
        {"mv: %s: not found\n", "mv: %s: не найдено\n"},
        {"mv: %s: rename failed\n", "mv: %s: не удалось переименовать\n"},
        {"mv: cannot open %s\n", "mv: не удалось открыть %s\n"},
        {"mv: cannot create %s\n", "mv: не удалось создать %s\n"},
        {"mv: write error on %s\n", "mv: ошибка записи в %s\n"},
        {"mv: %s: copied but could not remove source\n", "mv: %s: скопировано, но исходный файл удалить не удалось\n"},
        {"usage: readlink link\n", "использование: readlink link\n"},
        {"usage: seq [first [step]] last\n", "использование: seq [first [step]] last\n"},
        {"seq: step must not be zero\n", "seq: шаг не может быть нулём\n"},
        {"sha256sum: %s: cannot open\n", "sha256sum: %s: не удалось открыть\n"},
        {"sha256sum: %s: read error\n", "sha256sum: %s: ошибка чтения\n"},
        {"sort: %s: cannot open\n", "sort: %s: не удалось открыть\n"},
        {"sort: %s: read error\n", "sort: %s: ошибка чтения\n"},
        {"sort: input too large\n", "sort: слишком большой ввод\n"},
        {"usage: stat file...\n", "использование: stat file...\n"},
        {"stat: %s: not found\n", "stat: %s: не найдено\n"},
        {"tail: %s: cannot open\n", "tail: %s: не удалось открыть\n"},
        {"tail: %s: file too large or read error\n", "tail: %s: файл слишком велик или ошибка чтения\n"},
        {"tail: -n needs a number\n", "tail: для -n нужно число\n"},
        {"tail: bad number: %s\n", "tail: неверное число: %s\n"},
        {"usage: tar c|x|t [-v] [-f archive] [-C dir] [path...]\n", "использование: tar c|x|t [-v] [-f archive] [-C dir] [path...]\n"},
        {"tar: skipping unsupported member type '%c'\n", "tar: пропуск неподдерживаемого типа члена '%c'\n"},
        {"tee: %s: cannot open\n", "tee: %s: не удалось открыть\n"},
        {"usage: tr [-d] [-s] SET1 [SET2]\n", "использование: tr [-d] [-s] SET1 [SET2]\n"},
        {"usage: uniq [-c] [file]\n", "использование: uniq [-c] [file]\n"},
        {"uniq: %s: cannot open\n", "uniq: %s: не удалось открыть\n"},
        {"uniq: %s: file too large or read error\n", "uniq: %s: файл слишком велик или ошибка чтения\n"},
        {"usage: unzip [-l] [-d dir] archive.zip\n", "использование: unzip [-l] [-d dir] archive.zip\n"},
        {"wc: %s: cannot open\n", "wc: %s: не удалось открыть\n"},
        {"wc: %s: read error\n", "wc: %s: ошибка чтения\n"},
        {"wc: unknown option: %s\n", "wc: неизвестный параметр: %s\n"},
        {"usage: xxd [file]\n", "использование: xxd [file]\n"},
        {"usage: zip [-r] archive.zip file...\n", "использование: zip [-r] archive.zip file...\n"},
        {"zip: %s: cannot open\n", "zip: %s: не удалось открыть\n"},
        {"zcat: cannot exec /tmp/gunzip.elf\n", "zcat: не удалось запустить /tmp/gunzip.elf\n"},
        {"usage: lang [en|ru]\n", "использование: lang [en|ru]\n"},
        {"lang: cannot write /etc/locale (root required)\n", "lang: не удалось записать /etc/locale (нужен root)\n"},
        {"lang: write failed\n", "lang: ошибка записи\n"},
    };
    for (size_t i = 0; i < sizeof(tbl) / sizeof(tbl[0]); i++)
        if (strcmp(fmt, tbl[i].en) == 0) return tbl[i].ru;
    return fmt;
}

#endif
