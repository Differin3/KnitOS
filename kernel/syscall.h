#ifndef SYSCALL_H
#define SYSCALL_H

#include <stdint.h>
#include <stddef.h>

#define SYS_READ        0
#define SYS_WRITE       1
#define SYS_OPEN        2
#define SYS_CLOSE       3
#define SYS_IOCTL       4
#define SYS_DEVICE_LIST 5
#define SYS_DEVICE_INFO 6

#define SYS_SOCKET      7
#define SYS_BIND        8
#define SYS_LISTEN      9
#define SYS_ACCEPT      10
#define SYS_CONNECT     11
#define SYS_SEND        12
#define SYS_RECV        13
#define SYS_SOCK_CLOSE  14
#define SYS_EXIT        15
#define SYS_YIELD       16
#define SYS_RING3_DONE  17
#define SYS_LSEEK       18
#define SYS_STAT        19
#define SYS_FSTAT       20
#define SYS_DUP         21
#define SYS_FSYNC       22
#define SYS_LINK        23
#define SYS_UNLINK      24
#define SYS_CHMOD       25
#define SYS_SYNC        26
#define SYS_OPENAT      27
#define SYS_GETDENTS    28
#define SYS_MMAP_RO     29

#define SYS_GETUID      30
#define SYS_SETUID      31
#define SYS_CHOWN       32
#define SYS_GETCWD      33
#define SYS_CHDIR       34
#define SYS_SLEEP       35
#define SYS_EXEC        36

#define SYS_FORK        37
#define SYS_WAIT        38
#define SYS_PIPE        39
#define SYS_DUP2        40
#define SYS_GETPID      41
#define SYS_KILL        42
#define SYS_EXECVE      43
#define SYS_GETGID      44
#define SYS_SETGID      45
#define SYS_GETPPID     46

#define SYS_PTY_OPEN    47
#define SYS_ISATTY      48
#define SYS_CRYPTO      49
#define SYS_KCMD        50
#define SYS_PTY_RAW     51
#define SYS_SYSINFO     52
#define SYS_TASK_LIST   53
#define SYS_AUTH_CHECK  54   /* user_check_password(name, pass) -> 0/1 */
#define SYS_MKDIR       55   /* mkdir(path), только root из ring3 */
#define SYS_REAP        56   /* неблокирующий waitpid: pid ребёнка или 0 */
#define SYS_CHILD_COUNT 57   /* число живых (не-zombie) детей задачи */
#define SYS_RENAME      58   /* rename(oldpath, newpath) */
#define SYS_READ_NB     59   /* неблокирующий read (PTY slave / консоль) */
#define SYS_SYMLINK     60   /* symlink(target, linkpath) */
#define SYS_READLINK    61   /* readlink(path, buf, cap) -> length */
#define SYS_GETLANG     62   /* 1 if this task's messages are Russian */
#define SYS_SETLANG     63   /* set task message language: 0=en, 1=ru */
#define SYS_TIME        64   /* RTC Unix time (seconds), for libc/Lua os.time */

/* ---- мониторинг ресурсов (ftop) ---- */
struct sysinfo_s {
    uint32_t uptime_ms;
    uint32_t task_count;
    uint32_t current_pid;
    uint32_t heap_total;
    uint32_t heap_used;
    uint32_t heap_free;
    uint32_t asdir_used;
    uint32_t asdir_max;
    uint32_t frames_used;
    uint32_t frames_total;
    uint32_t pf_count;
    uint32_t disk_total;
    uint32_t disk_used;
    uint32_t disk_free;
    uint32_t net_rx_packets;
    uint32_t net_tx_packets;
    uint32_t net_rx_bytes;
    uint32_t net_tx_bytes;
    uint32_t net_rx_dropped;
    uint32_t net_tx_errors;
    uint32_t cpu_ticks;      /* всего тиков планировщика */
    uint32_t idle_ticks;     /* из них idle */
    uint32_t ncpu;           /* число активных CPU */
    uint32_t ram_total_bytes;/* общий объём RAM (выровненный) */
};

#define TASKINFO_NAME_MAX 16
struct taskinfo_s {
    int32_t  pid;
    int32_t  ppid;
    uint32_t state;       /* enum task_state */
    uint32_t uid;
    uint32_t gid;
    uint32_t is_user;
    uint32_t runs;
    uint32_t cpu_ticks;
    char     name[TASKINFO_NAME_MAX];
};

/* Крипто-операции (SYS_CRYPTO). */
struct kcrypto_req {
    uint32_t op;
    uint32_t in1; uint32_t in1_len;
    uint32_t in2; uint32_t in2_len;
    uint32_t in3; uint32_t in3_len;
    uint32_t in4; uint32_t in4_len;
    uint32_t out; uint32_t out_cap;
    int      result;
};
#define KC_SHA256       1
#define KC_HMAC_SHA256  2
#define KC_AEAD_ENC     3
#define KC_AEAD_DEC     4
#define KC_X25519       5
#define KC_RANDOM       6
#define KC_ED25519_KEYGEN 7
#define KC_ED25519_SIGN   8
#define KC_CHACHA20       9
#define KC_POLY1305       10
#define KC_ED25519_VERIFY 11

struct syscall_args {
    uint32_t arg0;
    uint32_t arg1;
    uint32_t arg2;
    uint32_t arg3;
    uint32_t arg4;
};

extern "C" int syscall_handler(struct syscall_args* args, uint32_t caller_cs);
void syscall_init();

#endif
