#include "lib/util.h"

int main(int argc, char** argv) {
    if (argc < 3) {
        printf("usage: chown UID[:GID] file...\n");
        return 1;
    }
    const char* spec = argv[1];
    const char* end = 0;
    unsigned int uid = 0, gid = 0;
    if (u_parse_u32(spec, &end, &uid) != 0) {
        printf("chown: bad uid: %s\n", spec);
        return 1;
    }
    int have_gid = 0;
    if (*end == ':') {
        if (u_parse_u32(end + 1, &end, &gid) != 0 || *end != 0) {
            printf("chown: bad uid:gid: %s\n", spec);
            return 1;
        }
        have_gid = 1;
    } else if (*end != 0) {
        printf("chown: bad uid: %s\n", spec);
        return 1;
    }
    int rc = 0;
    for (int i = 2; i < argc; i++) {
        unsigned int g = gid;
        if (!have_gid) {
            struct stat st;
            if (sys_stat(argv[i], &st) != 0) {
                printf("chown: %s: not found\n", argv[i]);
                rc = 1;
                continue;
            }
            g = st.gid;
        }
        if (sys_chown(argv[i], uid, g) != 0) {
            printf("chown: %s: failed\n", argv[i]);
            rc = 1;
        }
    }
    return rc;
}
