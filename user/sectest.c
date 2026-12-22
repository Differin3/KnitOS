// Privilege-boundary regression test (ring3 -> ring0).
//
// Run unprivileged: `runelf sectest` spawns this with uid 1000. It checks that
// a normal user cannot abuse kernel entry points that used to trust ring3:
//   - SYS_KCMD executes commands with the caller's rights (root-only denied),
//   - SYS_KILL cannot target a root-owned task,
//   - SYS_IOCTL / SYS_MMAP_RO (raw kernel pointers) are closed to ring3,
//   - password verification (PBKDF2) accepts the right password only.
#include "lib/libk.h"

static int g_fail = 0;

static void report(int ok, const char* name) {
    printf("sectest: %s %s\n", name, ok ? "ok" : "FAILED");
    if (!ok) g_fail++;
}

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    int uid = (int)sys_getuid();
    printf("sectest: start uid=%d pid=%d\n", uid, (int)sys_getpid());

    if (uid != 1000) {
        /* runelf spawns sectest as uid 1000; anywhere else the checks below
           are not meaningful (root is allowed to do all of it). */
        printf("sectest: SKIP (needs uid 1000)\n");
        return 0;
    }

    static char out[1024];

    /* 1) SYS_KCMD must not run privileged kernel commands for a normal user. */
    long n = sys_kcmd("useradd sectest_evil 2222", out, sizeof(out) - 1);
    int denied = 0;
    if (n >= 0) {
        out[n] = 0;
        if (strstr(out, "permission denied")) denied = 1;
    }
    report(denied, "kcmd-useradd-denied");

    /* 2) ...but ordinary commands still work with the caller's rights. */
    n = sys_kcmd("version", out, sizeof(out) - 1);
    int versioned = 0;
    if (n >= 0) {
        out[n] = 0;
        if (strstr(out, "KnitOS")) versioned = 1;
    }
    report(versioned, "kcmd-version-allowed");

    /* 3) A non-root task may not kill a root-owned task. */
    static struct taskinfo_s tasks[32];
    int nt = (int)sys_task_list(tasks, 32);
    int root_pid = -1;
    for (int i = 0; i < nt; i++) {
        if (tasks[i].uid == 0 && tasks[i].pid > 0) {
            root_pid = (int)tasks[i].pid;
            break;
        }
    }
    if (root_pid > 0) {
        report(sys_kill(root_pid, 0) < 0, "kill-root-denied");
    } else {
        printf("sectest: WARN no root-owned task found\n");
    }

    /* 4) Raw pointers into drivers / the kernel heap are not reachable. */
    report(syscall4(SYS_IOCTL, 0, 0, 0) < 0, "ioctl-denied");

    static char path[] = "/etc/passwd";
    unsigned int addr = 0, size = 0;
    long mr = syscall4(SYS_MMAP_RO,
                       (uint32_t)(unsigned long)path,
                       (uint32_t)(unsigned long)&addr,
                       (uint32_t)(unsigned long)&size);
    report(mr < 0, "mmap-ro-denied");

    /* 5) Password verification uses the kernel's PBKDF2 path. */
    report(sys_auth_check("demo", "demo") == 1, "auth-demo-ok");
    report(sys_auth_check("demo", "wrong-password") == 0, "auth-demo-wrong");
    report(sys_auth_check("no_such_user", "x") == 0, "auth-unknown-user");

    if (g_fail) {
        printf("sectest: FAILED (%d)\n", g_fail);
        return 1;
    }
    printf("sectest: ALL OK\n");
    return 0;
}
